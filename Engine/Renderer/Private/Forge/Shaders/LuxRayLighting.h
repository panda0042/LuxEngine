#ifndef LUX_RAY_LIGHTING_H
#define LUX_RAY_LIGHTING_H

#include "LuxRayVisibility.h"
#include "LuxRestirCommon.h"
#include "LuxRadianceCascadesLighting.h"

bool RayEffect(uint effect) {
#if defined(DIRECT3D12)
    effect &= LUX_DXR_SCENE_EFFECTS | LUX_DXR_DIFFUSE_FILTER | LUX_DXR_SPECULAR_FILTER;
#endif
    return (uint(gScene.rayOptions.x) & effect) != 0u;
}

float3 BiasRayOrigin(float3 position, float3 normal, float3 direction) {
    const float scale = max(abs(position.x), max(abs(position.y), abs(position.z)));
    const float bias = 0.002f + scale * 2.5e-7f;
    return position + normal * (dot(normal, direction) < 0.0f ? -bias : bias);
}

bool RayPointVisible(float3 position, float3 normal, float3 lightPosition) {
    const float3 origin = BiasRayOrigin(position, normal, lightPosition - position);
    const float3 delta = lightPosition - origin;
    const float distance = length(delta);
    return distance <= 0.008f ||
           !RayOccluded(origin, delta / distance, max(distance - 0.005f, 0.0011f));
}

uint RestirReceiverIndex(float2 pixel, float3 position, float3 normal) {
    const uint2 size = uint2(gScene.frameSize.xy);
    const uint spacing = RestirSpacing(size);
    const uint2 grid = RestirGrid(size, spacing);
    const uint2 cell = min(uint2(pixel) / spacing, grid - 1u);
    const uint index = (cell.y * grid.x + cell.x) * LUX_RESTIR_OUTPUT_FLOATS4;
    const float4 receiver = gRestirLighting[index];
    const float3 receiverNormal = gRestirLighting[index + 1u].xyz;
    const float3 delta = receiver.xyz - position;
    const float footprint = max(length(gScene.right.xyz) * gScene.frameSize.z,
                                length(gScene.up.xyz) * gScene.frameSize.w) *
                            float(spacing) * receiver.w;
    // Reject inputs across occluders, on cutout/deformed triangle silhouettes,
    // and when the raster shading normal disagrees with the ray-hit geometry.
    if (receiver.w <= 0.0f || dot(receiverNormal, normal) < 0.9f ||
        abs(dot(delta, receiverNormal)) > max(0.008f, receiver.w * 0.0015f) ||
        length(delta) > max(0.012f, footprint * 4.0f))
        return 0xffffffffu;
    return index;
}

float3 RestirDirectLighting(float4 reservoir, float3 position, float3 base, float metallic,
                            float roughness, float3 normal, float3 view, float3 tangent,
                            float3 coatNormal, float thickness, float3 geometric,
                            float skinFraction, float snow) {
    if (reservoir.y <= 0.0f)
        return float3(0.0f, 0.0f, 0.0f);
    const uint light = uint(reservoir.x);
    const float3 lightPosition = gLights.pointPositionRadius[light].xyz;
    const float3 origin = BiasRayOrigin(position, normal, lightPosition - position);
    const float3 delta = lightPosition - origin;
    const float distance = length(delta);
    if (distance > 0.008f && RayOccluded(origin, delta / distance, max(distance - 0.005f, 0.0011f)))
        return float3(0.0f, 0.0f, 0.0f);
    const float4 source = gLights.pointPositionRadius[light],
                 radiance = gLights.pointColorIntensity[light];
    const float3 sourceDelta = source.xyz - position;
    const float attenuation = LocalLightAttenuation(
        sourceDelta, source.w, gLights.pointDirectionOuter[light], gLights.pointPhotometry[light]);
    return PrincipledLighting(base, metallic, roughness, normal, view,
                              SafeDirection(sourceDelta, normal), tangent, coatNormal, thickness,
                              geometric, skinFraction, snow) *
           radiance.rgb * (max(radiance.w, 0.0f) * attenuation * reservoir.y);
}

float RayDirectionalShadow(float3 position, float3 normal, bool contributes, bool primary) {
    const float visibility = DirectionalShadow(position, normal, contributes);
    const float3 towardSun = -gLights.direction.xyz;
    if (!RayEffect(1u) || visibility <= 0.0f || dot(normal, towardSun) <= 0.0f)
        return visibility;
    const float3 origin = BiasRayOrigin(position, normal, towardSun);
    const float radius = gScene.materialRasterScale.z;
    const bool blocked = RayOccluded(origin, towardSun, gScene.rayOptions.y);
    if (!primary || radius <= 0.0f)
        return blocked ? 0.0f : visibility;
    if (gScene.shadowOptions.x > 0.5f && visibility >= 1.0f && !blocked)
        return 1.0f;

    const float3 axis = abs(towardSun.y) < 0.95f ? float3(0, 1, 0) : float3(1, 0, 0);
    const float3 tangent = normalize(cross(axis, towardSun));
    const float3 bitangent = cross(towardSun, tangent);
    float lit = blocked ? 0.0f : 1.0f;
    for (int i = 0; i < 4; ++i) {
        const float3 axisOffset = (i < 2 ? tangent : bitangent) * ((i & 1) == 0 ? radius : -radius);
        lit += RayOccluded(origin, normalize(towardSun + axisOffset), gScene.rayOptions.y) ? 0.0f
                                                                                           : 1.0f;
    }
    if (lit == 0.0f || lit == 5.0f)
        return lit == 0.0f ? 0.0f : visibility;

    // Only a mixed footprint needs the inner disk samples.
    for (int i = 0; i < 20; ++i) {
        const float2 disk = ShadowDiskTap(i, 20) * (0.92f * radius);
        const float3 direction = normalize(towardSun + tangent * disk.x + bitangent * disk.y);
        lit += RayOccluded(origin, direction, gScene.rayOptions.y) ? 0.0f : 1.0f;
    }
    return min(visibility, lit * 0.04f);
}

struct LuxRayHit {
    float distance;
    float3 normal;
    float3 geometricNormal;
    float3 base;
    float3 emissive;
    float metal;
    float roughness;
    float ior;
    float transmission;
};

float3 UnpackRayColor(uint packed) {
    const uint3 channels = (uint3(packed, packed, packed) >> uint3(0u, 10u, 20u)) & 1023u;
    return float3(channels) / 1023.0f;
}

float3 UnpackRayNormal(uint packed, float3 fallback) {
    return (packed & 0x80000000u) != 0u ? UnpackRayColor(packed) * 2.0f - 1.0f : fallback;
}

#if defined(DIRECT3D12)
float4 SampleRayMaterial(uint slot, float2 uv, float footprint, uint flags) {
    uint index = slot - 1u;
    float4 value;
    BeginNonUniformResourceIndex(index, LUX_RAY_MATERIAL_TEXTURE_COUNT);
    const int2 extent = GetDimensions(gRayMaterialTextures[index], NO_SAMPLER);
    const float lod = max(0.0f, log2(max(1.0f, footprint * float(max(extent.x, extent.y)))));
    if ((flags & (1u << 25u)) != 0u) {
        value = (flags & (1u << 24u)) != 0u
                    ? SampleLvlTex2D(gRayMaterialTextures[index], gSamplerPointWrap, uv, lod)
                    : SampleLvlTex2D(gRayMaterialTextures[index], gSamplerPointClamp, uv, lod);
    } else {
        value = (flags & (1u << 24u)) != 0u
                    ? SampleLvlTex2D(gRayMaterialTextures[index], gMaterialRepeat, uv, lod)
                    : SampleLvlTex2D(gRayMaterialTextures[index], gMaterialClamp, uv, lod);
    }
    EndNonUniformResourceIndex();
    return value;
}

float4 SampleRayProjection(uint slot, float2 uv, float footprint, uint flags, bool triplanar,
                           TriplanarProjection projection) {
    if (!triplanar)
        return SampleRayMaterial(slot, uv, footprint, flags);
    return SampleRayMaterial(slot, projection.uvX, footprint, flags) * projection.weight.x +
           SampleRayMaterial(slot, projection.uvY, footprint, flags) * projection.weight.y +
           SampleRayMaterial(slot, projection.uvZ, footprint, flags) * projection.weight.z;
}
#endif

struct LuxRayIntersection {
    float distance;
    uint instance;
    uint attributes;
    float2 barycentrics;
};

LuxRayIntersection QuerySurfaceIntersection(float3 origin, float3 direction) {
    LuxRayIntersection result;
    result.distance = -1.0f;
    result.instance = 0u;
    result.attributes = 0u;
    result.barycentrics = float2(0, 0);
    RayDesc ray;
    ray.Origin = origin;
    ray.Direction = direction;
    ray.TMin = 0.001f;
    ray.TMax = gScene.rayOptions.y;
    RayQueryClosestHit(gRayScene, RAY_TRAVERSAL_FLAG_DEFAULT, LUX_TRIANGLE_RAY_FLAGS, ray, 0x3u,
                       hit);
#if !defined(DIRECT3D12)
    RayQueryBeginForEachCandidate(hit) {
        RayQueryProceed(hit);
    }
    RayQueryEndForEachCandidate(hit)
#endif
        if (RayQueryIsHitTriangle(hit)) {
        result.instance = LUX_RAY_INSTANCE_STRIDE * RayQueryInstanceID(hit);
        const uint primitive =
            asuint(gRayInstances[result.instance + 1u].z) + RayQueryPrimitiveIndex(hit);
        result.attributes = LUX_RAY_TRIANGLE_STRIDE * primitive;
        result.barycentrics = RayQueryBarycentrics(hit);
        result.distance = RayQueryRayT(hit);
    }
    return result;
}

float3 RayFaceNormal(uint instance, float3 localFace, float3 fallback) {
    return SafeDirection(float3(dot(gRayInstances[instance + 2u].xyz, localFace),
                                dot(gRayInstances[instance + 3u].xyz, localFace),
                                dot(gRayInstances[instance + 4u].xyz, localFace)),
                         fallback);
}

LuxRayHit DecodeSurfaceIntersection(LuxRayIntersection intersection, float3 origin,
                                    float3 direction) {
    LuxRayHit surface;
    surface.distance = -1.0f;
    surface.normal = float3(0.0f, 1.0f, 0.0f);
    surface.geometricNormal = surface.normal;
    surface.base = float3(0.0f, 0.0f, 0.0f);
    surface.emissive = float3(0.0f, 0.0f, 0.0f);
    surface.metal = 0.0f;
    surface.roughness = 1.0f;
    surface.ior = 1.0f;
    surface.transmission = 0.0f;
    if (intersection.distance >= 0.0f) {
        const uint instance = intersection.instance;
        const float4 material = gRayInstances[instance];
        const float4 optics = gRayInstances[instance + 1u];
        const uint attributes = intersection.attributes;
        const float4 surfaceData = gRayTriangles[attributes];
        const float4 finalUv = gRayTriangles[attributes + 2u];
        const float4 vertexData = gRayTriangles[attributes + 3u];
        const float3 localFace = surfaceData.xyz;
        const float2 barycentrics = intersection.barycentrics;
        const float3 barycentric = float3(1.0f - barycentrics.x - barycentrics.y, barycentrics);
        const float3 localNormal =
            SafeDirection(UnpackRayNormal(asuint(surfaceData.w), localFace) * barycentric.x +
                              UnpackRayNormal(asuint(finalUv.w), localFace) * barycentric.y +
                              UnpackRayNormal(asuint(vertexData.w), localFace) * barycentric.z,
                          localFace);
        const float3 vertexColor = UnpackRayColor(asuint(vertexData.x)) * barycentric.x +
                                   UnpackRayColor(asuint(vertexData.y)) * barycentric.y +
                                   UnpackRayColor(asuint(vertexData.z)) * barycentric.z;
        const float4 rowX = gRayInstances[instance + 2u];
        const float4 rowY = gRayInstances[instance + 3u];
        const float4 rowZ = gRayInstances[instance + 4u];
        surface.distance = intersection.distance;
        const float3 shadingNormal = float3(dot(rowX.xyz, localNormal), dot(rowY.xyz, localNormal),
                                            dot(rowZ.xyz, localNormal));
        surface.geometricNormal = RayFaceNormal(instance, localFace, -direction);
        const float3 smoothNormal = SafeDirection(shadingNormal, surface.geometricNormal);
        surface.normal = dot(smoothNormal, surface.geometricNormal) > 0.0f
                             ? smoothNormal
                             : surface.geometricNormal;
        surface.base = material.rgb * vertexColor;
        surface.emissive = float3(rowX.w, rowY.w, rowZ.w);
        surface.metal = material.w;
        surface.roughness = optics.x;
        surface.ior = optics.y;
        surface.transmission = optics.w;
#if defined(DIRECT3D12)
        const float4 base = gRayInstances[instance + 5u];
        const uint flags = asuint(base.w);
        if ((flags & 0xffffffu) != 0u) {
            const float4 emission = gRayInstances[instance + 6u];
            const float4 projectionData = gRayInstances[instance + 7u];
            const float4 firstUv = gRayTriangles[attributes + 1u];
            const float2 uv = firstUv.xy * barycentric.x + firstUv.zw * barycentric.y +
                              finalUv.xy * barycentric.z;
            const bool projected = projectionData.w > 0.0f;
            TriplanarProjection projection = (TriplanarProjection)0;
            if (projected) {
                const float3 hitPoint = origin + direction * surface.distance - projectionData.xyz;
                const float3 objectPoint =
                    rowX.xyz * hitPoint.x + rowY.xyz * hitPoint.y + rowZ.xyz * hitPoint.z;
                projection = TriplanarCoordinates(objectPoint * projectionData.w, localNormal);
            }
            const float viewDistance = length(origin - gLights.camera.xyz) + surface.distance;
            const float incidence = max(abs(dot(direction, surface.geometricNormal)), 0.24f);
            const float uvDensity = projected ? projectionData.w : finalUv.z;
            const float pixelHeight = gScene.frameSize.w * MaterialRasterScale.y;
            const float footprint = 2.0f * length(gScene.up.xyz) * pixelHeight *
                                    gScene.skyLighting.z * viewDistance * emission.w * uvDensity /
                                    incidence;
            const uint albedoSlot = flags & 255u;
            const uint emissiveSlot = (flags >> 8u) & 255u;
            const uint roughnessSlot = (flags >> 16u) & 255u;
            if (albedoSlot)
                surface.base =
                    base.rgb * vertexColor *
                    SampleRayProjection(albedoSlot, uv, footprint, flags, projected, projection)
                        .rgb;
            if (emissiveSlot)
                surface.emissive = emission.rgb * SampleRayProjection(emissiveSlot, uv, footprint,
                                                                      flags, projected, projection)
                                                      .rgb;
            if (roughnessSlot)
                surface.roughness =
                    clamp(optics.x * SampleRayProjection(roughnessSlot, uv, footprint, flags,
                                                         projected, projection)
                                         .r,
                          0.045f, 1.0f);
        }
#endif
    }
    return surface;
}

LuxRayHit TraceClosestSurface(float3 origin, float3 direction) {
    const LuxRayIntersection intersection = QuerySurfaceIntersection(origin, direction);
    return DecodeSurfaceIntersection(intersection, origin, direction);
}

float3 RayEnvironment(float3 direction, float roughness) {
    if (gScene.skyLighting.x > .5f)
        return SkySpecularLighting(direction, roughness) * gScene.environment.w;
    if (gScene.options.y > 0.5f) {
        return SampleLvlTexCube(gSpecularEnv, gSamplerTrilinearClamp, RotateEnvironment(direction),
                                roughness * 7.0f)
                   .rgb *
               gScene.environment.w;
    }
    return gScene.environment.rgb * gScene.environment.w;
}

float3 RayDiffuseEnvironment(float3 normal) {
    if (gScene.skyLighting.x > .5f)
        return SkyDiffuseLighting(normal) * gScene.environment.w;
    if (gScene.options.y > 0.5f) {
        return SampleLvlTexCube(gDiffuseEnv, gSamplerTrilinearClamp, RotateEnvironment(normal),
                                0.0f)
                   .rgb *
               gScene.environment.w;
    }
    return gScene.environment.rgb * gScene.environment.w;
}

float3 ShadeRayHit(float3 position, float3 normal, float3 view, LuxRayHit surface) {
    const float3 sun = gLights.colorIntensity.rgb * max(gLights.colorIntensity.w, 0.0f);
    const float roughness = clamp(surface.roughness, 0.045f, 1.0f);
    float3 radiance =
        Brdf(surface.base, surface.metal, roughness, normal, view, -gLights.direction.xyz) * sun;
    radiance *= RayDirectionalShadow(position, normal, HasDirectLight(radiance), false);
    for (uint i = 0u; i < min(gLights.count.x, 16u); ++i) {
        const float4 light = gLights.pointPositionRadius[i];
        const float4 color = gLights.pointColorIntensity[i];
        const float3 delta = light.xyz - position;
        const float attenuation = LocalLightAttenuation(
            delta, light.w, gLights.pointDirectionOuter[i], gLights.pointPhotometry[i]);
        if (attenuation <= 0.0f || color.w <= 0.0f || dot(normal, delta) <= 0.0f)
            continue;
        if ((gLights.count.y & (1u << i)) != 0u &&
            !RayPointVisible(position, surface.geometricNormal, light.xyz))
            continue;
        radiance += Brdf(surface.base, surface.metal, roughness, normal, view,
                         SafeDirection(delta, normal)) *
                    color.rgb * max(0.0f, color.w) * attenuation;
    }
    return radiance;
}

// RGB contains incident radiance. W contains the first geometric hit distance or -1
// for a miss, allowing primary water refraction to retain the opaque-screen fallback.
float4 TraceRayPath(float3 origin, float3 direction, float roughness, uint bounces,
                    LuxRayHit surface) {
    float3 radiance = float3(0.0f, 0.0f, 0.0f);
    float3 throughput = float3(1.0f, 1.0f, 1.0f);
    const float firstDistance = surface.distance;
    for (uint bounce = 0u; bounce < bounces; ++bounce) {
        if (surface.distance < 0.0f)
            break;
        const float3 hitPosition = origin + direction * surface.distance;
        const bool entering = dot(surface.normal, direction) < 0.0f;
        const float3 normal = entering ? surface.normal : -surface.normal;
        const float dielectric = (surface.ior - 1.0f) / (surface.ior + 1.0f);
        const float f0 = surface.ior > 1.0f ? dielectric * dielectric : 0.04f;
        const float3 baseFresnel = lerp(float3(f0, f0, f0), surface.base, surface.metal);
        const float3 fresnel = Fresnel(dot(-direction, normal), baseFresnel);
        const float3 diffuse = RayDiffuseEnvironment(normal) * surface.base *
                               (1.0f - surface.metal) * (1.0f - fresnel);
        const float3 direct = ShadeRayHit(hitPosition, normal, -direction, surface);
        radiance +=
            throughput * (surface.emissive + (direct + diffuse) * (1.0f - surface.transmission));

        const float eta = entering ? rcp(surface.ior) : surface.ior;
        const float3 transmitted = refract(direction, normal, eta);
        const bool transmits =
            surface.transmission > 0.0f && dot(transmitted, transmitted) > 1e-10f;
        if (transmits) {
            direction = transmitted;
            throughput *= (1.0f - fresnel) * surface.transmission;
        } else {
            direction = reflect(direction, normal);
            if (surface.transmission <= 0.0f)
                throughput *= fresnel;
        }
        origin = BiasRayOrigin(hitPosition, normal, direction);
        roughness = max(roughness, surface.roughness);
        if (bounce + 1u < bounces)
            surface = TraceClosestSurface(origin, direction);
    }
    radiance += throughput * RayEnvironment(direction, roughness);
    return float4(radiance, firstDistance);
}

float4 TraceRayRadiance(float3 origin, float3 direction, float roughness, uint bounces) {
    return TraceRayPath(origin, direction, roughness, bounces,
                        TraceClosestSurface(origin, direction));
}

uint PixelRayHash(uint value) {
    value ^= value >> 16u;
    value *= 0x7feb352du;
    value ^= value >> 15u;
    value *= 0x846ca68bu;
    return value ^ (value >> 16u);
}

float3 DiffuseRay(float3 normal, uint seed) {
    float u = float(PixelRayHash(seed) & 0xffffu) / 65536.0f;
    float v = float(PixelRayHash(seed + 1u) & 0xffffu) / 65536.0f;
#if defined(DIRECT3D12)
    const float sequence = float(uint(gScene.rayOptions.x) >> 11u);
    u = frac(u + sequence * 0.754877666f);
    v = frac(v + sequence * 0.569840296f);
#endif
    const float radius = sqrt(u);
    const float angle = 6.28318531f * v;
    const float3 axis =
        abs(normal.y) < 0.999f ? float3(0.0f, 1.0f, 0.0f) : float3(1.0f, 0.0f, 0.0f);
    const float3 tangent = normalize(cross(axis, normal));
    const float3 bitangent = cross(normal, tangent);
    return tangent * (radius * cos(angle)) + bitangent * (radius * sin(angle)) +
           normal * sqrt(1.0f - u);
}

#if defined(DIRECT3D12)
float3 FilterDiffuseQuad(float3 sampleValue, float3 position, float3 normal) {
    float3 sum = sampleValue;
    float weight = 1.0f;
    const uint lane = WaveGetLaneIndex();
    const uint4 active = WaveActiveBallot(true);
    const uint quad = (active[lane >> 5u] >> (lane & 28u)) & 15u;
    const float pixelSize = max(length(gScene.right.xyz) * gScene.frameSize.z,
                                length(gScene.up.xyz) * gScene.frameSize.w) *
                            length(position - gLights.camera.xyz);
    const float radius = max(0.002f, 5.0f * pixelSize);
    // Ignore helper lanes and fragments outside this primitive or diffuse branch.
    UNROLL
    for (uint i = 0u; i < 4u; ++i) {
        const float3 neighbor = QuadReadLaneAt(sampleValue, i);
        const float3 delta = QuadReadLaneAt(position, i) - position;
        const float alignment = dot(normal, QuadReadLaneAt(normal, i));
        if (i != (lane & 3u) && (quad & (1u << i)) != 0u) {
            const float w = smoothstep(0.83f, 0.99f, alignment) *
                            saturate(1.0f - dot(delta, delta) / (radius * radius)) *
                            saturate(1.0f - abs(dot(normal, delta)) / (radius * 0.15f));
            sum += w * neighbor;
            weight += w;
        }
    }
    return sum / weight;
}
#endif

#if defined(LUX_WATER_TEMPORAL) || defined(LUX_DIFFUSE_TEMPORAL)
float2 EncodeRayNormal(float3 normal) {
    normal /= abs(normal.x) + abs(normal.y) + abs(normal.z);
    const float2 signXY = float2(normal.x >= 0.0f ? 1.0f : -1.0f, normal.y >= 0.0f ? 1.0f : -1.0f);
    return normal.z >= 0.0f ? normal.xy : (1.0f - abs(normal.yx)) * signXY;
}

float3 DecodeRayNormal(float2 encoded) {
    float3 normal = float3(encoded, 1.0f - abs(encoded.x) - abs(encoded.y));
    const float fold = saturate(-normal.z);
    normal.xy += float2(encoded.x >= 0.0f ? -fold : fold, encoded.y >= 0.0f ? -fold : fold);
    return normalize(normal);
}

#endif

#ifdef LUX_DIFFUSE_TEMPORAL
float4 PreviousDiffuse(float3 position, float3 objectPosition, float3 normal, uint drawIndex) {
    if (gScene.diffuseTemporal.x < 0.5f)
        return float4(0, 0, 0, 0);
    const float tag = InstanceField(float, drawIndex, previousWind.y);
    const float4 clip =
        tag > 0.0f ? mul(InstanceField(float4x4, drawIndex, previousMvp), float4(objectPosition, 1))
                   : mul(gScene.previousDiffuseViewProjection, float4(position, 1));
    if (clip.w <= 0.0f || clip.w > 65504.0f)
        return float4(0, 0, 0, 0);
    const float2 uv = clip.xy / clip.w * float2(0.5f, -0.5f) + 0.5f;
    if (any(uv < 0.0f) || any(uv >= 1.0f))
        return float4(0, 0, 0, 0);
    const int2 pixel = int2(uv * gScene.frameSize.xy);
    const float4 guide = LoadTex2D(gPreviousRayGuide, NO_SAMPLER, pixel, 0);
    if (guide.z <= 0.0f || guide.w != tag || abs(guide.z - clip.w) > max(0.004f, clip.w * 0.004f) ||
        dot(DecodeRayNormal(guide.xy), normal) < 0.94f)
        return float4(0, 0, 0, 0);
    return LoadTex2D(gPreviousRayLighting, NO_SAMPLER, pixel, 0);
}

float3 TemporalDiffuse(float3 position, float3 objectPosition, float3 normal, uint2 pixel,
                       uint seed, uint drawIndex, out(float4) history, out(float4) guide) {
    const float4 previous = PreviousDiffuse(position, objectPosition, normal, drawIndex);
    const float depth = dot(position - gScene.camera.xyz, gScene.forward.xyz);
    guide = float4(EncodeRayNormal(normal), min(depth, 65504.0f),
                   InstanceField(float, drawIndex, previousWind.y));
    const uint phase = uint(gScene.rayOptions.x) >> 11u;
    // A negative weight forces a fresh sample even if reprojection follows the same parity.
    [branch] if (previous.w > 0.0f && (((pixel.x >> 1u) ^ (pixel.y >> 1u) ^ phase) & 1u) != 0u) {
        history = float4(previous.rgb, -previous.w);
        return previous.rgb;
    }
    const float3 direction = DiffuseRay(normal, seed);
    const float3 origin = BiasRayOrigin(position, normal, direction);
    const float3 value = TraceRayRadiance(origin, direction, 1.0f, 1u).rgb;
    const float3 filtered = FilterDiffuseQuad(value, position, normal);
    const float3 luma = float3(.2126f, .7152f, .0722f);
    const float currentLight = dot(filtered, luma);
    const float pastLight = dot(previous.rgb, luma);
    const float change = abs(currentLight - pastLight) / (.12f + max(currentLight, pastLight));
    const float reset = smoothstep(.65f, .95f, change);
    const float count = 1.0f + min(abs(previous.w), 4.0f) * (1.0f - .8f * reset);
    const float3 result = lerp(previous.rgb, filtered, rcp(count));
    history = float4(clamp(result, 0.0f, 65504.0f), count);
    return history.rgb;
}
#endif

float3 RayEnvironmentLighting(float3 base, float metal, float roughness, float3 normal, float3 view,
                              float3 position, float2 pixel, float4 restirGI, float4 denoisedSpec,
                              float4 screenHit, float3 bent, float3 diffuseVisibility,
                              float specularVisibility
#ifdef LUX_DIFFUSE_TEMPORAL
                              ,
                              float3 objectPosition, uint drawIndex, out(float4) history,
                              out(float4) guide
#endif
) {
#ifdef LUX_DIFFUSE_TEMPORAL
    history = float4(0, 0, 0, 0);
    guide = float4(0, 0, 0, 0);
#endif
    const float nv = saturate(dot(normal, view));
    const float3 f0 = lerp(MaterialDielectricF0(), base, metal);
    const float3 fresnel = EnvironmentFresnel(f0, nv, roughness);
    const bool useIbl = gScene.options.y > 0.5f || gScene.skyLighting.x > 0.5f;
    const float3 diffuseWeight =
        (useIbl ? 1.0f - fresnel : float3(1.0f, 1.0f, 1.0f)) * (1.0f - metal) * base;
    float3 irradiance =
        (useIbl ? SurfaceIrradiance(bent) : gScene.environment.rgb * gScene.environment.w) *
        diffuseVisibility;
    const bool useCascades = RayEffect(64u);
    const bool traceDiffuse = RayEffect(8u);
    if (useCascades)
        irradiance = SampleRadianceCascades(position, normal, irradiance);
    if (restirGI.w > 0.0f) {
        irradiance = RayEffect(LUX_RESTIR_GI) ? restirGI.rgb
                                              : lerp(irradiance, restirGI.rgb, gScene.rayOptions.w);
    } else if (!useCascades && traceDiffuse && metal < 1.0f && gScene.rayOptions.w > 0.0f) {
        const uint seed = PixelRayHash(uint(pixel.x) + uint(pixel.y) * uint(gScene.frameSize.x));
#ifdef LUX_DIFFUSE_TEMPORAL
        const float3 bounce = TemporalDiffuse(position, objectPosition, normal, uint2(pixel), seed,
                                              drawIndex, history, guide);
#else
        const float3 first = DiffuseRay(normal, seed);
        const float3 origin = BiasRayOrigin(position, normal, first);
        const float3 a = TraceRayRadiance(origin, first, 1.0f, 1u).rgb;
        float3 bounce;
#if defined(DIRECT3D12)
        if (RayEffect(LUX_DXR_DIFFUSE_FILTER))
            bounce = FilterDiffuseQuad(a, position, normal);
        else
#endif
        {
            const float3 second = DiffuseRay(normal, seed ^ 0xa511e9b3u);
            const float3 b = TraceRayRadiance(origin, second, 1.0f, 1u).rgb;
            bounce = (a + b) * 0.5f;
        }
#endif
        irradiance = lerp(irradiance, bounce, gScene.rayOptions.w);
    }

    float3 reflected = float3(0.0f, 0.0f, 0.0f);
    const float3 direction = reflect(-view, normal);
    if (useIbl)
        reflected = RayEnvironment(direction, roughness) * specularVisibility;
    reflected = lerp(reflected, screenHit.rgb, screenHit.a);
    if (RayEffect(2u)) {
        float weight = 1.0f - smoothstep(0.25f, 0.85f, roughness);
#if defined(DIRECT3D12)
        if (RayEffect(LUX_DXR_SPECULAR_FILTER) && useIbl) {
            const float gloss = 1.0f - smoothstep(.24f, .48f, roughness);
            weight *= lerp(gloss, 1.0f, smoothstep(.05f, .5f, metal));
        }
#endif
        if (weight > 0.0f && denoisedSpec.w > 0.0f) {
            reflected = lerp(reflected, denoisedSpec.rgb, weight);
        } else if (weight > 0.0f) {
            const float3 origin = BiasRayOrigin(position, normal, direction);
            const float4 reflectedRay =
                TraceRayRadiance(origin, direction, roughness, uint(gScene.rayOptions.z));
            reflected = lerp(reflected, reflectedRay.rgb, weight);
        }
    }
    const float3 specularWeight = useIbl ? EnvironmentSpecular(f0, nv, roughness) : fresnel;
    return diffuseWeight * irradiance + reflected * specularWeight;
}

#endif
