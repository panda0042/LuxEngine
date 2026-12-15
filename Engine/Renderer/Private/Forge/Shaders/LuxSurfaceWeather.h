#ifndef LUX_SURFACE_WEATHER_H
#define LUX_SURFACE_WEATHER_H

// Periodic complex amplitudes decorrelate the wave trains without jumps at world rebases.
float2 RippleAmplitude(uint2 cell, uint mask, uint seed) {
    uint h = (cell.x & mask) * 0x9e3779b9u ^ (cell.y & mask) * 0x85ebca6bu ^ seed;
    h = (h ^ (h >> 16u)) * 0x7feb352du;
    h = (h ^ (h >> 15u)) * 0x846ca68bu;
    h ^= h >> 16u;
    return float2(float(h & 65535u), float(h >> 16u)) * (2.0f / 65535.0f) - 1.0f;
}

float2 RipplePacket(float2 pos, uint cells, uint seed) {
    const float2 p = frac(pos) * float(cells);
    const uint2 cell = uint2(p);
    const float2 fraction = frac(p);
    const float2 w = fraction * fraction * (3.0f - 2.0f * fraction);
    const uint mask = cells - 1u;
    const float2 a = lerp(RippleAmplitude(cell, mask, seed),
                          RippleAmplitude(cell + uint2(1, 0), mask, seed), w.x);
    const float2 b = lerp(RippleAmplitude(cell + uint2(0, 1), mask, seed),
                          RippleAmplitude(cell + uint2(1, 1), mask, seed), w.x);
    const float2 energy = 1.0f - 2.0f * w * (1.0f - w);
    return lerp(a, b, w.y) * rsqrt(energy.x * energy.y * (2.0f / 3.0f));
}

void AddRippleBand(float2 position, float2 dx, float2 dy, float2 windDir, float time, float2 cycles,
                   float frequency, uint cells, float slope, inout(float2) gradient,
                   inout(float) lostVariance) {
    const float tau = 6.2831853f;
    const float2 direction = normalize(cycles);
    const float alignment = dot(direction, windDir);
    const float amplitude = slope * (.38f + .62f * alignment * alignment);
    const float2 carrier = abs(float2(dot(dx, cycles), dot(dy, cycles)));
    const float2 envelope = float(cells) * .55f * float2(length(dx), length(dy));
    const float2 footprint = carrier + envelope;
    const float pixelPhase = tau * max(footprint.x, footprint.y);
    const float resolved = 1.0f - smoothstep(.85f, 3.14159f, pixelPhase);
    // Unresolved capillary waves still roughen the specular lobe.
    lostVariance += .5f * amplitude * amplitude * (1.0f - resolved * resolved);
    if (resolved > .001f) {
        const float2 packet = RipplePacket(position, cells, uint(frequency));
        const float heading = alignment < 0.0f ? -1.0f : 1.0f;
        const float travel = heading * frac(time * frequency);
        const float place = dot(position, cycles);
        const float phase = tau * frac(place - travel);
        float wave = dot(packet, float2(cos(phase), sin(phase)));
        if (abs(alignment) < .2f) {
            const float opposite = tau * frac(place + travel);
            const float reverse = dot(packet, float2(cos(opposite), sin(opposite)));
            wave = lerp(reverse, wave, .5f + .5f * smoothstep(0.0f, .2f, abs(alignment)));
        }
        gradient += direction * (resolved * amplitude * wave);
    }
}

float RainHash(float2 p) {
    p -= floor(p / 1024.0f) * 1024.0f;
    float3 h = frac(p.xyx * float3(.1031f, .11369f, .13787f));
    h += dot(h, h.yzx + 19.19f);
    return frac((h.x + h.y) * h.z);
}

// Independent raindrop centres and arrival times. Neighbour cells retain expanding
// rings crossing cell boundaries. High-frequency slopes fade into unresolved variance.
float2 RainSlopes(float2 p, float clock, float rain, float footprint) {
    if (rain <= .001f || footprint > .18f)
        return float2(0, 0);
    const float2 cell = floor(p);
    const float2 f = frac(p);
    float2 slope = float2(0, 0);
    for (int y = -1; y <= 1; ++y)
        for (int x = -1; x <= 1; ++x) {
            const float2 id = cell + float2(x, y);
            const float t = clock + RainHash(id + 43.0f);
            const float cycle = floor(t);
            const float age = frac(t);
            const float2 seed = id + float2(17, 31) * fmod(cycle, 1024.0f);
            const float2 delta = f - float2(x, y) - float2(RainHash(seed), RainHash(seed + 8.70f));
            const float r = length(delta);
            const float d = r - age * .8f;
            const float envelope = exp(-100.0f * d * d - 3.0f * age) * smoothstep(0.0f, .09f, age);
            slope += delta / max(r, .005f) * cos(d * 51.0f) * envelope;
        }
    return rain * .13f * slope * (1.0f - smoothstep(.025f, .18f, footprint));
}

float3 RippleNormal(float3 world, float3 n, out(float) variance) {
    variance = 0.0f;
    const float strength = gDraw.surfaceWeather.y;
    if (strength <= 0.0f)
        return n;
    const float2 worldDx = ddx(world.xz), worldDy = ddy(world.xz);
    const float2 pos0 = (world.xz + gScene.weatherOrigin.xy) / 256.0f;
    const float2 cycle = 6.2831853f * pos0;
    const float2 pos = pos0 + .007f * float2(sin(cycle.y * 3.0f + sin(cycle.x)),
                                             sin(cycle.x * 2.0f + cos(cycle.y * 3.0f)));
    const float2 dx = ddx(pos), dy = ddy(pos);
    const float time = gScene.wind.z / 4096.0f;
    const float speed = length(gScene.wind.xy);
    const float2 windDir = speed > .001f ? gScene.wind.xy / speed : float2(1, 0);
    float2 gradient = float2(0, 0);
    AddRippleBand(pos, dx, dy, windDir, time, float2(41, -38), 2390, 64u, .051f, gradient,
                  variance);
    AddRippleBand(pos, dx, dy, windDir, time, float2(81, 46), 3087, 128u, .061f, gradient,
                  variance);
    AddRippleBand(pos, dx, dy, windDir, time, float2(57, 114), 3612, 128u, .062f, gradient,
                  variance);
    AddRippleBand(pos, dx, dy, windDir, time, float2(199, -89), 4691, 256u, .055f, gradient,
                  variance);
    AddRippleBand(pos, dx, dy, windDir, time, float2(349, -71), 6038, 256u, .080f, gradient,
                  variance);
    AddRippleBand(pos, dx, dy, windDir, time, float2(174, 443), 6982, 512u, .075f, gradient,
                  variance);
    AddRippleBand(pos, dx, dy, windDir, time, float2(1703, 986), 14320, 2048u, .068f, gradient,
                  variance);
    AddRippleBand(pos, dx, dy, windDir, time, float2(1129, -2153), 15966, 2048u, .052f, gradient,
                  variance);
    const float gain = strength * (.18f + .82f * saturate(speed / 6.0f));
    const float patchGain = .86f + .14f * sin(cycle.x * 5.0f + cos(cycle.y * 3.0f));
    variance *= gain * gain * patchGain * patchGain;
    gradient *= patchGain;
    gradient += RainSlopes(pos0 * 1024.0f, gScene.wind.z, gDraw.surfaceWeather.z,
                           max(length(worldDx), length(worldDy)) * 4.0f);
    const float3 worldSlope = float3(gradient.x, 0, gradient.y);
    return SafeDirection(n - gain * (worldSlope - n * dot(n, worldSlope)), n);
}

float ApplyFoliageSnow(float3 objectPosition, float3 authored, float3 geometric,
                       inout(float3) albedo, inout(float3) normal, inout(float) roughness) {
    const float amount = gDraw.surfaceWeather.w;
    if (amount <= 0.0f)
        return 0.0f;
    const float drift = sin(dot(objectPosition, float3(2.7f, 4.1f, -1.8f))) *
                        sin(dot(objectPosition, float3(-3.1f, 1.3f, 5.7f)));
    const float facing = lerp(authored.y, normal.y * dot(authored, geometric), 0.25f);
    const float value = dot(saturate(albedo), float3(0.2126f, 0.7152f, 0.0722f));
    const float detail = lerp(0.36f, 1.0f, smoothstep(0.012f, 0.054f, value));
    const float cover = amount * detail * smoothstep(-0.52f, 0.60f, facing + drift * 0.28f);
    const float3 snow = float3(0.76f, 0.82f, 0.90f) * (0.96f + 0.04f * drift);
    albedo = lerp(albedo, snow, cover);
    normal = SafeDirection(lerp(normal, geometric, 0.30f * cover), geometric);
    roughness = lerp(roughness, 0.88f, cover);
    return cover;
}

void ApplySurfaceWetness(float3 pos, float3 geometric, float metal, inout(float3) albedo,
                         inout(float3) normal, inout(float) roughness) {
    if (gDraw.surfaceWeather.x <= 0.0f)
        return;
    // Horizontal faces retain rain; vertical faces drain. Use the geometric normal so
    // small normal-map variations don't create a false rain mask on walls.
    const float film = gDraw.surfaceWeather.x * (.18f + .82f * saturate(geometric.y));
    const float absorption = film * (1.0f - metal) * (.25f + .75f * roughness);
    albedo *= lerp(float3(1, 1, 1), pow(clamp(albedo, .035f, 1.0f), float3(.32f, .32f, .32f)),
                   absorption);
    roughness = lerp(roughness, min(roughness, .065f + .14f * roughness), film);
    const float2 xz = pos.xz + gScene.weatherOrigin.xy;
    const float2 phase = xz * (6.2831853f / 256.0f);
    const float depression = .5f + .24f * sin(phase.x * 29.0f + sin(phase.y * 13.0f)) +
                             .22f * cos(phase.y * 19.0f - phase.x * 9.0f);
    const float puddle = smoothstep(.48f, .92f, film) * smoothstep(.25f, .72f, depression) *
                         smoothstep(.93f, .995f, geometric.y);
    roughness = lerp(roughness, .045f, puddle);
    const float2 drops = RainSlopes(xz * 4.0f, gScene.wind.z, gDraw.surfaceWeather.z * puddle,
                                    4.0f * max(length(ddx(pos.xz)), length(ddy(pos.xz))));
    normal = SafeDirection(lerp(normal, geometric, max(.6f * film * film, puddle)) -
                               float3(drops.x, 0, drops.y),
                           normal);
}
#endif
