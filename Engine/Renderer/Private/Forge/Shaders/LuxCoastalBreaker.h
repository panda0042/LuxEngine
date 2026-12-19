#ifndef LUX_COASTAL_BREAKER_H
#define LUX_COASTAL_BREAKER_H

#ifdef __cplusplus
#include <algorithm>
#include <cmath>
namespace LuxEngine::CoastalBreakerDetail {
using std::abs;
using std::exp;
using std::floor;
using std::max;
using std::min;
using std::sin;
#endif

struct CoastalBreakerSample {
    float horizontal;
    float height;
    float foam;
    float capFoam;
    float apronFoam;
};

struct CoastalSpillingProfile {
    float age;
    float crestX;
    float section;
    float alongShore;
    float group;
    float crestPacket;
    float trailingDistance;
    float trailingStrength;
};

float BreakerSmooth(float edge0, float edge1, float value) {
    const float t = max(0.0f, min(1.0f, (value - edge0) / (edge1 - edge0)));
    return t * t * (3.0f - 2.0f * t);
}

CoastalBreakerSample EvaluateCoastalBreakerSample(float x, float z, float time, float height,
                                                  bool horizontalOnly) {
    CoastalBreakerSample wave;
    wave.horizontal = wave.height = wave.foam = wave.capFoam = wave.apronFoam = 0.0f;
    if (x < -14.0f || x > 16.0f || abs(z) >= 31.0f || height <= 0.0f)
        return wave;

    const float cycle =
        time * 0.25f + z * 0.024f + sin(z * 0.24f) * 0.042f + sin(z * 0.61f) * 0.014f + 0.14f;
    const float age = cycle - floor(cycle);
    const float section = 0.5f + 0.5f * sin(z * 0.48f + sin(z * 0.18f) * 0.63f);
    const float envelope =
        BreakerSmooth(0.045f, 0.24f, age) * (1.0f - BreakerSmooth(0.825f, 0.99f, age)) *
        (1.0f - BreakerSmooth(21.0f, 31.0f, abs(z))) * BreakerSmooth(-14.0f, -12.4f, x) *
        (1.0f - BreakerSmooth(14.25f, 16.0f, x));
    const float tall = BreakerSmooth(2.05f, 3.60f, height);
    const float crestX = 8.0f - 18.0f * age + (0.65f + 0.33f * tall) * sin(z * 0.25f) -
                         (0.25f + 0.10f * tall) * sin(z * 0.53f);
    const float distance = x - crestX;
    if (envelope <= 0.0f)
        return wave;

    const float curl = BreakerSmooth(0.415f + 0.065f * section, 0.615f + 0.025f * section, age);
    const float plunge = BreakerSmooth(0.636f + 0.045f * section, 0.814f + 0.032f * section, age);
    const float relax = BreakerSmooth(0.753f + 0.018f * section, 0.927f + 0.015f * section, age);
    const float size = BreakerSmooth(1.0f, 2.10f, height);
    const float lip =
        (distance + 0.07f + 0.37f * plunge) /
        ((0.66f + 0.10f * section + 0.14f * size + 0.14f * plunge) * (1.0f + 0.39f * tall));
    const float crest = exp(-lip * lip);
    const float gain = height * envelope * (0.955f + 0.095f * sin(z * 0.69f));
    wave.horizontal = -gain * 1.035f * curl * (1.0f - 0.87f * relax) * crest;
    if (horizontalOnly)
        return wave;

    const float width = (distance < 0.0f ? 1.05f - 0.35f * curl : 2.66f + 0.35f * section) *
                        (1.0f + 0.12f * size) * (1.0f + 0.45f * tall);
    const float slope = distance / width;
    const float face = exp(-slope * slope);
    const float spread = BreakerSmooth(0.709f + 0.01f * section, 0.946f, age);
    const float runup = (distance + 0.72f + (2.52f + 0.68f * tall) * spread) /
                        (0.69f + 1.39f * spread + 0.18f * size + 0.23f * tall);
    const float whitewater = plunge * exp(-runup * runup);
    const float elevatedFace = face * (1.0f - 0.58f * relax) * (1.0f - 0.54f * plunge * crest) +
                               0.25f * curl * (1.0f - plunge) * crest;
    const float touchdown =
        BreakerSmooth(0.744f + 0.012f * section, 0.833f + 0.012f * section, age);
    const float lipFall = (0.22f + 0.27f * tall) * touchdown * crest;
    wave.height = gain * (max(0.0f, elevatedFace - lipFall) + 0.08f * whitewater);
    const float lipFoam = crest * curl * (0.44f + 0.44f * plunge) * (1.0f - 0.65f * relax);
    wave.foam =
        min(1.0f, (lipFoam + whitewater * 1.03f) * envelope * BreakerSmooth(0.0f, 0.20f, height));
    return wave;
}

CoastalBreakerSample EvaluateCoastalBreaker(float x, float z, float time, float height) {
    return EvaluateCoastalBreakerSample(x, z, time, height, false);
}

float CoastalArcOffset(float z, float halfLength, float sagitta) {
    const float t = z / halfLength;
    return sagitta * t * t;
}

float ArcAttenuation(float z, float halfLength) {
    return 1.0f - BreakerSmooth(halfLength - min(18.0f, 0.25f * halfLength), halfLength, abs(z));
}

float SpillingCycle(float z, float time, float groupShift) {
    return time * 0.25f + 0.14f + z * 0.020f + 0.057f * sin(z * 0.23f) + 0.027f * sin(z * 0.52f) +
           0.036f * groupShift;
}

struct CoastalWash {
    float reach;
    float distanceInland;
    float elapsed;
    float coverage;
    float ebb;
};

CoastalWash CoastalWashAt(float d, float z, float time, float height) {
    const float groupShift = sin(time * 0.3926991f + z * 0.106f);
    const float cycle = SpillingCycle(z, time, groupShift);
    const float fringe = 0.13f * sin(z * 2.7f + d * 1.4f) + 0.055f * sin(z * 6.2f);
    CoastalWash wash;
    wash.reach = min(7.7f, 4.35f * height) * (0.93f + 0.08f * groupShift + 0.06f * sin(z * 0.46f));
    wash.distanceInland = -d + fringe;
    wash.coverage =
        1.0f - BreakerSmooth(0.78f * wash.reach, wash.reach + 0.25f, wash.distanceInland);
    const float arrival = cycle - 0.645f + d * 0.047f;
    wash.elapsed = arrival - floor(arrival);
    // Delay the return by the travel time to the runup limit and back, within one cycle.
    const float roundTrip = (0.047f + 0.026f) * max(0.0f, wash.reach + d);
    const float retreat = arrival - min(0.45f, roundTrip);
    const float age = retreat - floor(retreat);
    wash.ebb =
        wash.coverage * BreakerSmooth(0.0f, 0.24f, age) * (1.0f - BreakerSmooth(0.24f, 0.53f, age));
    return wash;
}

float CoastalFilm(float d, float z, float time, float height, float halfLength) {
    if (d < -9.0f || abs(z) >= halfLength || height <= 0.0f)
        return 0.0f;
    const float edge = ArcAttenuation(z, halfLength);
    if (d >= 0.0f)
        return edge;
    const CoastalWash wash = CoastalWashAt(d, z, time, height);
    const float stain =
        1.0f - BreakerSmooth(0.24f * wash.reach, wash.reach * 1.25f + 0.37f, wash.distanceInland);
    const float after = exp(-2.6f * wash.elapsed);
    const float arrival = BreakerSmooth(0.92f, 1.0f, wash.elapsed);
    const float saturation =
        min(1.0f, 0.48f * stain + 0.12f * wash.ebb +
                      0.67f * wash.coverage * (after + arrival * (1.0f - after)));
    const float drainage = BreakerSmooth(0.0f, max(0.45f, 0.42f * wash.reach), -d);
    return edge * BreakerSmooth(-9.0f, -8.0f, d) * (1.0f - drainage * (1.0f - saturation));
}

CoastalSpillingProfile SpillingProfileAt(float z, float time) {
    const float groupPhase = time * 0.3926991f + z * 0.106f;
    const float groupShift = sin(groupPhase);
    const float cycle = SpillingCycle(z, time, groupShift);
    const float chop = sin(z * 1.07f - 2.0f * groupPhase + 0.71f * sin(z * 0.41f + groupPhase));
    const float packet = 0.5f + 0.5f * sin(z * 0.74f + 2.0f * groupPhase + 0.81f * chop);
    CoastalSpillingProfile profile;
    profile.age = cycle - floor(cycle);
    profile.crestX = 8.2f - 18.35f * profile.age + 0.61f * sin(z * 0.16f) +
                     0.44f * sin(z * 0.43f + 0.9f * groupShift) + 0.22f * chop;
    profile.section = 0.5f + 0.5f * sin(z * 0.48f + 0.65f * sin(z * 0.19f + groupPhase));
    profile.alongShore = 1.0f - BreakerSmooth(24.0f, 31.0f, abs(z));
    profile.group = 0.90f + 0.10f * groupShift;
    profile.crestPacket = BreakerSmooth(0.22f, 0.84f, packet);
    profile.trailingDistance = 5.15f + 0.79f * sin(z * 0.30f - groupPhase) + 0.44f * chop;
    profile.trailingStrength = 0.18f + 0.13f * (0.5f + 0.5f * sin(z * 0.52f - 2.0f * groupPhase));
    return profile;
}

CoastalBreakerSample EvaluateCoastalSpillingProfile(float x, float height,
                                                    CoastalSpillingProfile profile,
                                                    bool horizontalOnly) {
    CoastalBreakerSample wave;
    wave.horizontal = wave.height = wave.foam = wave.capFoam = wave.apronFoam = 0.0f;
    if (x <= -14.0f || x >= 16.0f || height <= 0.0f || profile.alongShore <= 0.0f)
        return wave;

    const float age = profile.age;
    const float section = profile.section;
    const float packet = profile.crestPacket;
    const float distance = x - profile.crestX;
    const float envelope = BreakerSmooth(0.02f, 0.28f, age) *
                           (1.0f - BreakerSmooth(0.89f, 0.995f, age)) * profile.alongShore *
                           BreakerSmooth(-14.0f, -11.7f, x) *
                           (1.0f - BreakerSmooth(13.7f, 16.0f, x));
    if (envelope <= 0.0f)
        return wave;

    const float steepen = BreakerSmooth(0.31f, 0.57f + 0.045f * section, age);
    const float spill = BreakerSmooth(0.48f + 0.11f * section, 0.70f + 0.07f * section, age);
    const float spread = BreakerSmooth(0.64f, 0.915f, age);
    const float lift = (distance + 0.23f + 0.28f * spread) / (1.48f + 0.28f * spread);
    wave.horizontal = -min(0.27f * height, 0.56f) * envelope * steepen * (1.0f - 0.68f * spread) *
                      exp(-lift * lift);
    if (horizontalOnly)
        return wave;

    const float front =
        2.46f - (0.61f + 0.20f * packet) * steepen + 0.48f * section + 1.05f * spread;
    const float back = 3.49f + 0.68f * section + 0.43f * spread;
    const float face = distance / (distance < 0.0f ? front : back);
    const float bore = (distance + 0.87f + 1.65f * spread) / (1.43f + 1.57f * spread);
    const float whitewater = exp(-bore * bore);
    const float crown = (distance + 0.18f) / (0.77f + 0.30f * section + 0.25f * spread);
    const float trailing = (distance - profile.trailingDistance) / (1.36f + 0.46f * section);
    const float shoulder = profile.trailingStrength * exp(-trailing * trailing);
    const float localCrown =
        0.21f * exp(-crown * crown) * packet * steepen * (1.0f - 0.83f * spread);
    wave.height = height * profile.group * envelope *
                  ((0.71f + 0.085f * section + 0.037f * packet) * (1.0f - 0.64f * spread) *
                       (1.0f - 0.19f * spill) * exp(-face * face) +
                   (0.07f + 0.065f * spread) * spill * whitewater + localCrown + shoulder);

    const float whitecap = (distance + 0.12f + 0.42f * spread) / (1.03f + 0.62f * spill);
    const float cap = exp(-whitecap * whitecap) * (0.46f + 0.25f * packet + 0.18f * spill) *
                      steepen * (1.0f - 0.54f * spread);
    const float apron = (0.20f + 0.38f * spread) * (0.80f + 0.20f * section) * spill * whitewater;
    const float wake = spill * (0.13f + 0.12f * packet) * BreakerSmooth(0.0f, 1.5f, distance) *
                       (1.0f - BreakerSmooth(1.5f, 4.0f + 2.0f * spread, distance));
    const float windFleck = shoulder * packet * (0.10f + 0.27f * steepen);
    const float foamEnvelope = envelope * BreakerSmooth(0.0f, 0.20f, height);
    wave.capFoam = min(1.0f, cap * foamEnvelope);
    wave.apronFoam = min(1.0f, (apron + wake + windFleck) * foamEnvelope);
    wave.foam = min(1.0f, wave.capFoam + wave.apronFoam);
    return wave;
}

CoastalBreakerSample EvaluateCoastalSpillingBreakerSample(float x, float z, float time,
                                                          float height, bool horizontalOnly) {
    if (x <= -14.0f || x >= 16.0f || abs(z) >= 31.0f || height <= 0.0f) {
        CoastalBreakerSample wave;
        wave.horizontal = wave.height = wave.foam = wave.capFoam = wave.apronFoam = 0.0f;
        return wave;
    }
    return EvaluateCoastalSpillingProfile(x, height, SpillingProfileAt(z, time), horizontalOnly);
}

CoastalBreakerSample EvaluateArcProfile(float x, float z, float time, float height,
                                        CoastalSpillingProfile profile) {
    CoastalBreakerSample wave = EvaluateCoastalSpillingProfile(x, height, profile, false);
    const float d = x + 4.0f;
    if (d <= -9.0f || d >= 3.0f || height <= 0.0f || profile.alongShore <= 0.0f)
        return wave;
    const CoastalWash wash = CoastalWashAt(d, z, time, height);
    const float ebb = wash.ebb * profile.alongShore * BreakerSmooth(-9.0f, -8.0f, d) *
                      (1.0f - BreakerSmooth(0.0f, 3.0f, d));
    const float sheet = ebb * min(height, 1.5f);
    wave.horizontal += 0.095f * sheet;
    wave.height += 0.055f * sheet;
    wave.apronFoam += (1.0f - wave.apronFoam) * 0.17f * sheet;
    wave.foam = min(1.0f, wave.capFoam + wave.apronFoam);
    return wave;
}

CoastalBreakerSample EvaluateArcBreaker(float d, float z, float time, float height,
                                        float halfLength) {
    if (d <= -10.0f || d >= 20.0f || abs(z) >= halfLength || height <= 0.0f) {
        CoastalBreakerSample wave;
        wave.horizontal = wave.height = wave.foam = wave.capFoam = wave.apronFoam = 0.0f;
        return wave;
    }
    CoastalSpillingProfile profile = SpillingProfileAt(z, time);
    profile.alongShore = ArcAttenuation(z, halfLength);
    return EvaluateArcProfile(d - 4.0f, z, time, height, profile);
}

#ifdef __cplusplus
}
#endif
#endif
