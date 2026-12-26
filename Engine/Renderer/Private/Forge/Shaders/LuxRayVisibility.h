#ifndef LUX_RAY_VISIBILITY_H
#define LUX_RAY_VISIBILITY_H

// LuxRayTracing builds triangle BLASes only. Vulkan does not require primitive culling support.
#if defined(DIRECT3D12)
// The Forge's DXR query macros already call Proceed once. These flags exclude both candidate types.
#define LUX_TRIANGLE_RAY_FLAGS (RAY_FLAG_FORCE_OPAQUE | RAY_FLAG_SKIP_AABB)
#else
#define LUX_TRIANGLE_RAY_FLAGS RAY_FLAG_FORCE_OPAQUE
#endif

// The caller supplies an already biased origin and a normalized direction.
bool RayOccluded(float3 origin, float3 direction, float maxDistance) {
    RayDesc ray;
    ray.Origin = origin;
    ray.Direction = direction;
    ray.TMin = 0.001f;
    ray.TMax = maxDistance;
    // Only opaque instances block sunlight. Water uses a separate instance mask.
    RayQueryAnyHit(gRayScene, RAY_TRAVERSAL_FLAG_DEFAULT, LUX_TRIANGLE_RAY_FLAGS, ray, 0x1u, hit);
#if !defined(DIRECT3D12)
    RayQueryBeginForEachCandidate(hit) {
        RayQueryProceed(hit);
    }
    RayQueryEndForEachCandidate(hit)
#endif
        return RayQueryIsHitTriangle(hit);
}

#endif
