#include <LuxEngine/Renderer/Water/OceanSpectrum.hpp>
#include <LuxEngine/Scene/Entity.hpp>
#include <LuxEngine/Scene/Scene.hpp>
#include <algorithm>
#include <cmath>
#include <iostream>
#include <limits>
#include <numbers>
#include <stdexcept>

using namespace LuxEngine;

namespace {

void Check(bool value, const char* message) {
    if (!value)
        throw std::runtime_error(message);
}

void TestSpectrum() {
    OceanSpectrum ocean;
    Check(!ocean.Sample({}) && !ocean.Update(0), "uninitialized ocean must reject sampling");
    OceanSpectrumSettings settings;
    settings.resolution = 32;
    settings.spectrumAmplitude = .02;
    settings.foamThreshold = 1;
    Check(ocean.Initialize(settings), "initialize ocean");
    auto invalid = settings;
    invalid.resolution = 30;
    Check(!ocean.Initialize(invalid) && ocean.Grid().size() == 32 * 32,
          "invalid reconfiguration must preserve the previous grid");
    Check(!ocean.Update(std::numeric_limits<double>::infinity()), "infinite time accepted");

    constexpr double time = 4;
    const Vec2 point{12.25, 6.8};
    Check(ocean.Update(time), "sample at finite time");
    const auto sample = ocean.Sample(point).value();
    const auto repeated = ocean.Sample(point + Vec2{-settings.patchLength, settings.patchLength});
    const auto moved =
        ocean.SampleAtSurface(point + Vec2{sample.displacement.x, sample.displacement.z});
    Check(repeated && (repeated->displacement - sample.displacement)
                              .Dot(repeated->displacement - sample.displacement) < 1e-12,
          "ocean grid is not periodic");
    Check(moved && std::abs(moved->displacement.y - sample.displacement.y) < .002,
          "displaced-coordinate surface query does not find the wave");

    const auto hasFoam = std::any_of(ocean.Grid().begin(), ocean.Grid().end(),
                                     [](const auto& p) { return p.foam > .1; });
    Check(hasFoam, "choppy spectrum does not create compression foam");
    double meanHeight = 0;
    for (const auto& p : ocean.Grid()) {
        meanHeight += p.displacement.y;
        Check(std::abs(p.normal.Dot(p.normal) - 1) < 1e-10 && p.normal.y >= 0,
              "ocean normal is not an upward unit vector");
        Check(std::abs(p.foam -
                       std::clamp((settings.foamThreshold - p.jacobian) / settings.foamSoftness, 0.,
                                  1.)) < 1e-10,
              "foam does not follow the displacement Jacobian");
    }
    Check(std::abs(meanHeight) < 1e-8, "the zero frequency introduced a sea level offset");
    constexpr double epsilon = 1e-4;
    Check(ocean.Update(time - epsilon), "sample before time");
    const auto before = ocean.Sample(point)->displacement;
    Check(ocean.Update(time + epsilon), "sample after time");
    const auto after = ocean.Sample(point)->displacement;
    const Vec3 velocityError = (after - before) * (.5 / epsilon) - sample.velocity;
    Check(velocityError.Dot(velocityError) < 1e-10,
          "spectral velocity does not match temporal displacement");

    settings.foamHalfLifeSeconds = .6;
    Check(ocean.Initialize(settings) && ocean.Update(time), "initialize persistent whitecaps");
    std::vector<double> coverage;
    for (const auto& cell : ocean.Grid())
        coverage.push_back(cell.foam);
    Check(ocean.Update(time + .6), "advance one foam half-life");
    bool foundResidue = false;
    for (size_t i = 0; i < coverage.size(); ++i) {
        const auto& cell = ocean.Grid()[i];
        const double source =
            std::clamp((settings.foamThreshold - cell.jacobian) / settings.foamSoftness, 0., 1.);
        Check(std::abs(cell.foam - std::max(source, .5 * coverage[i])) < 1e-9,
              "passive coverage follows elapsed simulation time");
        foundResidue |= cell.foam > source + .01;
    }
    Check(foundResidue && ocean.Update(time), "releasing whitecaps and rewinding the ocean");
    for (size_t i = 0; i < coverage.size(); ++i)
        Check(std::abs(ocean.Grid()[i].foam - coverage[i]) < 1e-9, "seek clears foam history");
    settings.choppiness = 0;
    Check(ocean.Initialize(settings) && ocean.Update(time), "initialize height-only spectrum");
    for (const auto& p : ocean.Grid())
        Check(std::abs(p.displacement.x) < 1e-9 && std::abs(p.displacement.z) < 1e-9 &&
                  std::abs(p.jacobian - 1) < 1e-9 && p.foam < 1e-9,
              "height-only spectrum has lateral displacement or foam");

    settings.windSpeed = 0;
    Check(ocean.Initialize(settings), "initialize still water");
    for (const auto& p : ocean.Grid())
        Check(p.displacement.Dot(p.displacement) == 0 && p.normal.y == 1,
              "still water is not flat");

    constexpr double amplitude = .28, phase = .3, swellTime = .75;
    constexpr int32 modeX = 2, modeZ = -3;
    settings.swells[0] = {modeX, modeZ, amplitude, phase};
    const double frequency =
        std::sqrt(9.81 * 2 * std::numbers::pi * std::hypot(modeX, modeZ) / settings.patchLength);
    for (const uint32 resolution : {8u, 16u, 32u, 64u, 128u, 256u}) {
        settings.resolution = resolution;
        const double x = resolution - 2, z = 3;
        const double spacing = settings.patchLength / resolution;
        const double angle = phase + frequency * swellTime +
                             2 * std::numbers::pi * (x * modeX + z * modeZ) / resolution;
        Check(ocean.Initialize(settings) && ocean.Update(swellTime), "initialize diagonal swell");
        const auto swell = ocean.Sample({x * spacing, z * spacing}).value();
        Check(std::abs(swell.displacement.y - amplitude * std::cos(angle)) < 1e-10 &&
                  std::abs(swell.velocity.y + amplitude * frequency * std::sin(angle)) < 1e-10,
              "swell phase or velocity differs from its spectral mode across FFT rows or columns");
    }
    settings.swells[0].modeX = static_cast<int32>(settings.resolution / 2);
    Check(!ocean.Initialize(settings), "Nyquist swell mode must be rejected");
}

void TestBuoyancy() {
    OceanBuoyancySettings settings;
    settings.radius = .25;
    const double mass = 10;
    const double dt = 1. / 60;
    OceanSample water;
    Check(OceanBuoyancyImpulse(water, .3, {2, 0, 0}, mass, dt, settings).Dot({1, 1, 1}) == 0,
          "dry buoy received an impulse");
    const auto shallow = OceanBuoyancyImpulse(water, 0, {2, 0, 0}, mass, dt, settings);
    const auto deep = OceanBuoyancyImpulse(water, -.25, {2, 0, 0}, mass, dt, settings);
    Check(deep.y > shallow.y * 1.99 && shallow.y > mass * settings.gravity * dt &&
              deep.x < shallow.x && shallow.x < 0,
          "buoyancy does not track displaced volume or fluid drag");

    Scene scene;
    auto buoy = scene.CreateEntity("ocean buoy");
    auto& transform = buoy.GetComponent<TransformComponent>();
    auto& body = buoy.AddComponent<Rigidbody3DComponent>();
    body.type = BodyType::Dynamic;
    body.mass = static_cast<float>(mass);
    buoy.AddComponent<BoxCollider3DComponent>().size = {.5, .5, .5};
    Check(scene.AddImpulse3D(buoy.GetId(), shallow), "Jolt scene rejected buoyancy impulse");
    scene.OnUpdate(dt);
    Vec3 velocity;
    Check(scene.GetVelocity3D(buoy.GetId(), velocity) && velocity.y > 0 && transform.position.y > 0,
          "buoyancy impulse did not lift the Jolt body against gravity");
}

void TestCurvedSurf() {
    CoastalArc arc{{13., -8.}, 740.f, 100.f, 5.33f};
    Check(arc.IsValid() && arc.ShoreX(-8) == 13 && arc.ShoreX(732) == 113,
          "arc offsets are in metres");
    Check(arc.ShoreX(-378) == 38 && arc.ShoreX(362) == 38, "shore follows a symmetric quadratic");
    const auto period = arc.periodSeconds * 64.;
    double peak = 0, foam = 0, wet = 0, dry = 1, tail = 0;
    for (int i = 0; i < 740; ++i) {
        const double t = i / 60.;
        const Vec2 onShore{arc.ShoreX(553.), 553.};
        const Vec2 sand{onShore.x - 2.4, onShore.y};
        const auto sample = arc.Sample(onShore, t, 1.05f);
        const auto repeat = arc.Sample(onShore, t + period, 1.05f);
        Check(sample && repeat && sample->normal.y > .7 &&
                  std::abs(repeat->displacement.y - sample->displacement.y) < .001,
              "long arc waves wrap without a pop");
        peak = std::max(peak, sample->displacement.y);
        foam = std::max(foam, sample->foam);
        const auto film = arc.Wetness(sand, t, 1.05f);
        Check(film && *film >= 0 && *film <= 1, "wet film is bounded");
        wet = std::max(wet, double(*film));
        dry = std::min(dry, double(*film));
        const auto wash = arc.Sample(sand, t, 1.05f);
        if (wash && wash->displacement.y < .05)
            tail = std::max(tail, double(*film));
    }
    Check(peak > .38 && foam > .10, "breakers reach the ends of a kilometre beach");
    unsigned breaking = 0;
    for (int i = 0; i < 140; ++i) {
        const double t = i * .05;
        if (const auto x = arc.CrestX(553., t, 1.05f)) {
            const auto sample = arc.Sample({*x, 553.}, t, 1.05f);
            Check(sample && sample->foam > .08 && sample->displacement.y > .09,
                  "spray emission follows aerated crests");
            ++breaking;
        }
    }
    Check(breaking > 18 && breaking < 110 && !arc.CrestX(733, 2, 1) && !arc.CrestX(0, 0, 0) &&
              !arc.CrestX(0, 2, -1),
          "spray starts and ends with each breaking wave");
    Check(wet > .65 && dry < wet - .13 && tail > .46, "sand holds moisture as the wave recedes");
    for (int i = 0; i < 100; ++i) {
        const auto wet = arc.Wetness({13.0001, -8}, i * .08, 1.1f).value();
        const auto dry = arc.Wetness({12.9999, -8}, i * .08, 1.1f).value();
        Check(std::abs(wet - dry) < .001f, "discontinuous moisture at still water line");
    }
    Check(arc.Wetness({-30, 0}, 2, 1) == 0 && arc.Wetness({14, -8}, 0, 1) == 1 &&
              arc.Wetness({14, -8}, 0, 0) == 0 && arc.Wetness({300, 800}, 2, 1) == 0,
          "dry land, water, disabled waves and arc ends");
    Check(arc.Sample({118, 732}, 2, 1)->displacement.y == 0 &&
              arc.Sample({12, 553}, 2, 1)->displacement.y == 0,
          "no residual breaker at the boundary or at the old uncurved position");
    const double bad = std::numeric_limits<double>::quiet_NaN();
    Check(!arc.Sample({bad, 0}, 0, 1) && !arc.Wetness({}, bad, 1) && !arc.Sample({}, 0, 5),
          "invalid input rejected");
    const auto saved = arc;
    arc.periodSeconds = 0;
    Check(!arc.IsValid() && !arc.Sample({}, 0, 1) && !arc.Wetness({}, 0, 1),
          "invalid arc rejected");
    arc = saved;
    arc.halfLength = 0;
    Check(!arc.IsValid(), "zero extent rejected");
    arc = saved;
    Check(arc.Sample({13, -8}, 2, 1).has_value(), "valid coast reusable after rejection");
}

void TestShoreReturn() {
    const CoastalArc arc{{17., -9.}, 80, 14, 4};
    const Vec2 sand{arc.center.x - 2., arc.center.y};
    double returnFlow = 0, recedingFoam = 0;
    for (int frame = 0; frame < 240; ++frame) {
        const double t = frame / 60.;
        const auto sample = arc.Sample(sand, t, 1.2f).value();
        if (sample.displacement.x > 0 && sample.velocity.x > 0) {
            returnFlow = std::max(returnFlow, sample.displacement.x);
            recedingFoam = std::max(recedingFoam, sample.foam);
            Check(arc.Wetness(sand, t, 1.2f).value() > .30f, "backwash over dry sand");
        }
    }
    const float jump =
        std::abs(arc.Wetness({8., -9.}, 0., 4).value() - arc.Wetness({7.9999, -9.}, 0., 4).value());
    std::cout << "Backwash displacement (m): " << returnFlow << " foam: " << recedingFoam
              << " wetness edge: " << jump << '\n';
    Check(jump < .001f, "wet film has a hard cut at nine metres inland");
    Check(returnFlow > .04 && recedingFoam > .06, "no seaward foam after the wave breaks");
    const Vec2 upperBeach{arc.center.x - 7.5, arc.center.y};
    for (int frame = 180; frame <= 194; ++frame)
        Check(arc.Sample(upperBeach, frame / 60., 4).value().displacement.x <= 0,
              "return flow starts before the incoming wave reaches the upper beach");
    const auto before = arc.Sample(sand, .1, 1.2f).value();
    Check(!arc.Sample(sand, .1, -1) && !arc.Wetness(sand, .1, 5), "invalid wash accepted");
    const auto retry = arc.Sample(sand, .1, 1.2f).value();
    Check(before.displacement.x > 0 && before.displacement.x == retry.displacement.x &&
              before.foam == retry.foam && before.velocity.x == retry.velocity.x,
          "rejected inputs changed the return flow");
    Check(arc.Sample(sand, 0., 0)->foam == 0 && arc.Wetness(sand, 0., 0) == 0,
          "disabled breakers leave a wet strip");
}

void TestCoastalBreaker() {
    const auto crest = SampleCoastalBreaker({-3.52, 0}, 2, 1.28f);
    const auto advanced = SampleCoastalBreaker({-5.32, 0}, 2.4, 1.28f);
    Check(crest.displacement.y > 1 && crest.displacement.x < -.6 && crest.foam > .4,
          "the breaking crest must lift, pitch landward and produce foam");
    Check(advanced.displacement.y > .8 && advanced.foam > crest.foam,
          "the breaker and its foam must progress shoreward");
    const auto leftLip = SampleCoastalBreaker({-4.5, 0}, 2, 1.6f);
    const auto rightLip = SampleCoastalBreaker({-4, 0}, 2, 1.6f);
    Check(rightLip.displacement.x + .5 < leftLip.displacement.x,
          "the crest must fold over the shoreward face at the coastal preset height");
    const auto highCrest = SampleCoastalBreaker({-3.52, 0}, 2, 1.6f);
    Check(highCrest.displacement.y > crest.displacement.y + .2 &&
              highCrest.displacement.x >= -1.1 * 1.6,
          "a higher breaker must grow without exceeding the horizontal solver interval");
    constexpr float surfHeight = 2.05f;
    const auto tallCrest = SampleCoastalBreaker({-3.52, 0}, 2, surfHeight);
    const auto barrelFace = SampleCoastalBreaker({-4.77, 0}, 2, surfHeight);
    const auto barrelLip = SampleCoastalBreaker({-4.27, 0}, 2, surfHeight);
    Check(tallCrest.displacement.y > 2.3 && barrelLip.displacement.y > 1 &&
              barrelLip.displacement.x + .5 < barrelFace.displacement.x &&
              tallCrest.displacement.x >= -1.1 * surfHeight,
          "the surf crest must noticeably overhang the taller plunging face");
    const auto fallingLip = SampleCoastalBreaker({-6.58, 0}, 2.6, surfHeight);
    const auto shoulder = SampleCoastalBreaker({-5.32, 0}, 2.6, surfHeight);
    Check(fallingLip.displacement.y < shoulder.displacement.y - .4 &&
              fallingLip.foam > shoulder.foam + .4,
          "the lip must fall ahead of the shoulder and leave thicker whitewater");
    constexpr float largeSwellHeight = 3.60f;
    const auto largeCrest = SampleCoastalBreaker({-3.52, 0}, 2, largeSwellHeight);
    const auto largeShoulder = SampleCoastalBreaker({-1.75, 0}, 2, largeSwellHeight);
    const auto largeFront = SampleCoastalBreaker({-4.5, 0}, 2, largeSwellHeight);
    const auto largeLip = SampleCoastalBreaker({-4, 0}, 2, largeSwellHeight);
    Check(largeCrest.displacement.y > 4 && largeShoulder.displacement.y > 2.8 &&
              largeLip.displacement.x + .5 < largeFront.displacement.x &&
              largeCrest.displacement.x >= -1.1 * largeSwellHeight,
          "a large swell must have a broad shoulder and an overturning crest within the solver "
          "interval");
    constexpr double landingTime = 2.72, lipX = -7.56;
    const auto landingLip = SampleCoastalBreaker({lipX, 0}, landingTime, largeSwellHeight);
    const double noseX = lipX + landingLip.displacement.x;
    const auto receivingWater =
        SampleCoastalBreaker({noseX - .24, 0}, landingTime, largeSwellHeight);
    Check(landingLip.displacement.x < -2 && landingLip.foam > .7 &&
              std::abs(landingLip.displacement.y - receivingWater.displacement.y) < .35,
          "the plunging lip must reach the water below while the crest is still folded");
    const auto spreadingFoam = SampleCoastalBreaker({-10.5, 0}, 3, largeSwellHeight);
    const auto fadingEdge = SampleCoastalBreaker({-13.999, 0}, 3, largeSwellHeight);
    Check(spreadingFoam.foam > .5 && spreadingFoam.displacement.y < .24 &&
              fadingEdge.displacement.Dot(fadingEdge.displacement) < 1e-8,
          "the large breaker must leave low spreading foam and fade smoothly at the strip edge");
    const auto runup = SampleCoastalBreaker({-11, 0}, 2.9, 1.28f);
    Check(runup.displacement.y < .18 && runup.foam > .45,
          "foam must move onto the shoreward side after the crest falls");
    const auto boundary = SampleCoastalBreaker({0, 32}, 2.4, 1.28f);
    const auto inactive = SampleCoastalBreaker({-3.52, 0}, 2, 0);
    Check(boundary.displacement.Dot(boundary.displacement) == 0 && boundary.foam == 0 &&
              inactive.displacement.Dot(inactive.displacement) == 0,
          "the breaker must fade out by the end of the coastal strip and allow disabling");

    for (float height : {0.f, 1.28f, largeSwellHeight, 4.f})
        for (double time : {-253.28, 0., 2., 2.72, 3.1, 258.72})
            for (double z : {-31., -23.5, -8., 0., 12., 30., 31.})
                for (double x = -14.5; x <= 16.5; x += .25)
                    Check(SampleCoastalBreakerHorizontal({x, z}, time, height) ==
                              SampleCoastalBreaker({x, z}, time, height).displacement.x,
                          "the position-only query must match full breaker deformation");
}

void TestCoastalSpillingBreaker() {
    constexpr float coastHeight = 1.12f;
    const auto crestX = CoastalSpillingCrestX(0, 2, coastHeight);
    const auto spillingX = CoastalSpillingCrestX(0, 2.9, coastHeight);
    const auto alongshoreX = CoastalSpillingCrestX(8, 2, coastHeight);
    Check(crestX && spillingX && alongshoreX && *spillingX < *crestX - 3 &&
              std::abs(*alongshoreX - *crestX) > 1,
          "the beach crest must travel shoreward and vary along the shoreline");
    const auto crest = SampleCoastalSpillingBreaker({*crestX, 0}, 2, coastHeight);
    const auto shoulder = SampleCoastalSpillingBreaker({*crestX + 2, 0}, 2, coastHeight);
    const auto trailing = SampleCoastalSpillingBreaker({*crestX + 4.5, 0}, 2, coastHeight);
    const auto apron = SampleCoastalSpillingBreaker({*spillingX - 4, 0}, 2.9, coastHeight);
    const Vec2 wakePoint{*spillingX + 3, 0};
    const auto wake = SampleCoastalSpillingBreaker(wakePoint, 2.9, coastHeight);
    const auto clear = SampleCoastalSpillingBreaker({*spillingX + 8, 0}, 2.9, coastHeight);
    std::cout << "Spilling wake foam: " << wake.foam << " offshore: " << clear.foam << '\n';
    Check(wake.foam > .14 && wake.foam < apron.foam && clear.foam < .08 &&
              SampleCoastalSpillingBreaker(wakePoint, 2.9, 0).foam == 0 &&
              std::abs(SampleCoastalSpillingBreaker(wakePoint, 258.9, coastHeight).foam -
                       wake.foam) < 1e-4,
          "broken surf leaves a fading wake without whitening the next swell");
    Check(crest.displacement.y > .6 && crest.foam > .55 &&
              shoulder.displacement.y > .6 * crest.displacement.y && apron.foam > .35 &&
              apron.displacement.y < .25,
          "a broad shoulder must spill into a low shoreward foam apron");
    Check(trailing.displacement.y > .28 * crest.displacement.y &&
              trailing.displacement.y < .70 * crest.displacement.y && trailing.foam < .20,
          "the following swell must stay low and mostly clear before it breaks");
    const auto repeated = SampleCoastalSpillingBreaker({*crestX, 0}, 258, coastHeight);
    Check((repeated.displacement - crest.displacement)
                      .Dot(repeated.displacement - crest.displacement) < 1e-8 &&
              std::abs(repeated.foam - crest.foam) < 1e-4,
          "spilling wave groups must repeat at the render clock wrap");
    Check(!CoastalSpillingCrestX(31, 2, coastHeight) && !CoastalSpillingCrestX(0, 2, 0) &&
              SampleCoastalSpillingBreaker({16, 0}, 2, coastHeight).foam == 0,
          "the beach profile must fade out at the coastal strip limits");

    constexpr double dx = .125;
    constexpr float roughSeaHeight = 1.48f;
    for (float height : {coastHeight, roughSeaHeight, 4.f})
        for (double time : {-253.28, 0., 1.5, 2., 2.72, 3.1, 7.25, 13.75})
            for (double z : {-31., -23.5, -8., 0., 12., 30., 31.}) {
                auto previous = SampleCoastalSpillingBreaker({-14.5, z}, time, height);
                for (double x = -14.5 + dx; x <= 16.5; x += dx) {
                    const auto wave = SampleCoastalSpillingBreaker({x, z}, time, height);
                    const double spacing = dx + wave.displacement.x - previous.displacement.x;
                    Check(spacing > .60 * dx && SampleCoastalSpillingBreakerHorizontal(
                                                    {x, z}, time, height) == wave.displacement.x,
                          "beach breakers must not fold and position queries must agree");
                    if (height <= roughSeaHeight) {
                        const double slopeLimit = height == coastHeight ? .80 : 1.10;
                        Check(std::abs(wave.displacement.y - previous.displacement.y) <
                                  slopeLimit * spacing,
                              "cinematic and rough surf must not form a vertical face");
                    }
                    previous = wave;
                }
            }
}

} // namespace

int main() {
    try {
        TestSpectrum();
        TestCurvedSurf();
        TestShoreReturn();
        TestCoastalBreaker();
        TestCoastalSpillingBreaker();
        TestBuoyancy();
        std::cout << "Ocean FFT, surface queries, Jacobian foam and Jolt buoyancy verified\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
