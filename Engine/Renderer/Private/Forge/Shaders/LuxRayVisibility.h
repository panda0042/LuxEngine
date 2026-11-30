#ifndef LUX_RAY_VISIBILITY_H
#define LUX_RAY_VISIBILITY_H

// The caller supplies an already biased origin and a normalized direction.
bool RayOccluded(float3 origin, float3 direction, float maxDistance) {
    RayDesc ray;
    ray.Origin = origin;
    ray.Direction = direction;
    ray.TMin = 0.001f;
    ray.TMax = maxDistance;
    // Only opaque instances block sunlight. Water uses a separate instance mask.
    RayQueryAnyHit(gRayScene, RAY_TRAVERSAL_FLAG_DEFAULT, RAY_FLAG_FORCE_OPAQUE, ray, 0x1u, hit);
    RayQueryBeginForEachCandidate(hit) {
        RayQueryProceed(hit);
    }
    RayQueryEndForEachCandidate(hit) return RayQueryIsHitTriangle(hit);
}

// Four equal-area, symmetric disc taps. A point source retains the single-ray path.
float RaySunVisibility(float3 origin, float3 towardSun, float range, float angularRadius) {
    if (angularRadius <= 0.0f)
        return RayOccluded(origin, towardSun, range) ? 0.0f : 1.0f;
    const float3 axis = abs(towardSun.y) < 0.999f ? float3(0, 1, 0) : float3(1, 0, 0);
    const float3 tangent = normalize(cross(axis, towardSun)) * (tan(angularRadius) * 0.5f);
    const float3 bitangent = cross(towardSun, tangent);
    float visibility = 0.0f;
    for (uint tap = 0u; tap < 4u; ++tap) {
        const float3 sampleDirection = normalize(towardSun +
            ((tap & 1u) == 0u ? tangent : -tangent) +
            ((tap & 2u) == 0u ? bitangent : -bitangent));
        visibility += RayOccluded(origin, sampleDirection, range) ? 0.0f : 0.25f;
    }
    return visibility;
}

#endif
