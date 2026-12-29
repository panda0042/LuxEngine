#ifndef LUX_LIGHT_ATTENUATION_H
#define LUX_LIGHT_ATTENUATION_H

float LocalLightAttenuation(float3 delta, float radius, float4 directionOuter, float4 photometry) {
    if (radius <= 0.0f)
        return 0.0f;
    const float distanceSquared = dot(delta, delta);
    const float distance = sqrt(distanceSquared);
    const float normalizedDistance = distance / max(radius, 1e-5f);
    float attenuation = saturate(1.0f - normalizedDistance);
    attenuation *= attenuation;
    if (photometry.y > 0.5f) {
        const float normalizedSquared = normalizedDistance * normalizedDistance;
        const float window = saturate(1.0f - normalizedSquared * normalizedSquared);
        attenuation = window * window / max(distanceSquared, 0.01f);
    }
    if (directionOuter.w > -1.0f) {
        const float angle = dot(directionOuter.xyz, -delta / max(distance, 1e-5f));
        const float width = photometry.x - directionOuter.w;
        const float cone = width > 1e-5f ? saturate((angle - directionOuter.w) / width)
                                         : step(directionOuter.w, angle);
        attenuation *= cone * cone * (3.0f - 2.0f * cone);
    }
    return attenuation;
}

#endif
