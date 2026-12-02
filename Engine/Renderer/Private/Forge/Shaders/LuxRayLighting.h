#ifndef LUX_RAY_LIGHTING_H
#define LUX_RAY_LIGHTING_H

#include "LuxRayVisibility.h"
#include "LuxRestirCommon.h"
#include "LuxRadianceCascadesLighting.h"

bool RayEffect(uint effect) {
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
                            float skinFraction) {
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
    const float attenuation = saturate(1.0f - length(sourceDelta) / max(source.w, .00001f));
    return PrincipledLighting(base, metallic, roughness, normal, view,
                              SafeDirection(sourceDelta, normal), tangent, coatNormal, thickness,
                              geometric, skinFraction) *
           radiance.rgb * (max(radiance.w, 0.0f) * attenuation * attenuation * reservoir.y);
}

float RayDirectionalShadow(float3 position, float3 normal) {
    const float visibility = DirectionalShadow(position, normal);
    const float3 towardSun = -gLights.direction.xyz;
    if (!RayEffect(1u) || visibility <= 0.0f || dot(normal, towardSun) <= 0.0f)
        return visibility;
    const float3 origin = BiasRayOrigin(position, normal, towardSun);
    return RayOccluded(origin, towardSun, gScene.rayOptions.y) ? 0.0f : visibility;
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
    RayQueryClosestHit(gRayScene, RAY_TRAVERSAL_FLAG_DEFAULT, RAY_FLAG_FORCE_OPAQUE, ray, 0x3u,
                       hit);
    RayQueryBeginForEachCandidate(hit) {
        RayQueryProceed(hit);
    }
    RayQueryEndForEachCandidate(hit) if (RayQueryIsHitTriangle(hit)) {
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
            const float footprint = 2.0f * length(gScene.up.xyz) * gScene.frameSize.w *
                                    viewDistance * emission.w * uvDensity / incidence;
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
        Brdf(surface.base, surface.metal, roughness, normal, view, -gLights.direction.xyz) * sun *
        RayDirectionalShadow(position, normal);
    for (uint i = 0u; i < min(gLights.count.x, 16u); ++i) {
        const float4 light = gLights.pointPositionRadius[i];
        const float4 color = gLights.pointColorIntensity[i];
        const float3 delta = light.xyz - position;
        const float falloff = saturate(1.0f - length(delta) / max(light.w, 1e-5f));
        radiance += Brdf(surface.base, surface.metal, roughness, normal, view,
                         SafeDirection(delta, normal)) *
                    color.rgb * max(0.0f, color.w) * falloff * falloff;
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
    const float u = float(PixelRayHash(seed) & 0xffffu) / 65536.0f;
    const float v = float(PixelRayHash(seed + 1u) & 0xffffu) / 65536.0f;
    const float radius = sqrt(u);
    const float angle = 6.28318531f * v;
    const float3 axis =
        abs(normal.y) < 0.999f ? float3(0.0f, 1.0f, 0.0f) : float3(1.0f, 0.0f, 0.0f);
    const float3 tangent = normalize(cross(axis, normal));
    const float3 bitangent = cross(normal, tangent);
    return tangent * (radius * cos(angle)) + bitangent * (radius * sin(angle)) +
           normal * sqrt(1.0f - u);
}

float3 RayEnvironmentLighting(float3 base, float metal, float roughness, float3 normal, float3 view,
                              float3 position, float2 pixel, float4 restirGI, float4 denoisedSpec,
                              float4 screenHit, float3 bent, float3 diffuseVisibility,
                              float specularVisibility) {
    const float nv = saturate(dot(normal, view));
    const float3 f0 = lerp(float3(0.04f, 0.04f, 0.04f), base, metal);
    const float3 fresnel =
        f0 + (max(float3(1.0f - roughness, 1.0f - roughness, 1.0f - roughness), f0) - f0) *
                 pow(1.0f - nv, 5.0f);
    const bool useIbl = gScene.options.y > 0.5f || gScene.skyLighting.x > 0.5f;
    const float3 diffuseWeight =
        (useIbl ? 1.0f - fresnel : float3(1.0f, 1.0f, 1.0f)) * (1.0f - metal) * base;
    float3 irradiance = RayDiffuseEnvironment(bent) * diffuseVisibility;
    const bool useCascades = RayEffect(64u);
    const bool traceDiffuse = RayEffect(8u);
    if (useCascades)
        irradiance = SampleRadianceCascades(position, normal, irradiance);
    if (restirGI.w > 0.0f) {
        irradiance = RayEffect(LUX_RESTIR_GI) ? restirGI.rgb
                                              : lerp(irradiance, restirGI.rgb, gScene.rayOptions.w);
    } else if (!useCascades && traceDiffuse && metal < 1.0f && gScene.rayOptions.w > 0.0f) {
        const uint seed = PixelRayHash(uint(pixel.x) + uint(pixel.y) * uint(gScene.frameSize.x));
        const float3 first = DiffuseRay(normal, seed);
        const float3 second = DiffuseRay(normal, seed ^ 0xa511e9b3u);
        const float3 origin = BiasRayOrigin(position, normal, first);
        const float3 a = TraceRayRadiance(origin, first, 1.0f, 1u).rgb;
        const float3 b = TraceRayRadiance(origin, second, 1.0f, 1u).rgb;
        irradiance = lerp(irradiance, (a + b) * 0.5f, gScene.rayOptions.w);
    }

    float3 reflected = float3(0.0f, 0.0f, 0.0f);
    const float3 direction = reflect(-view, normal);
    if (useIbl)
        reflected = RayEnvironment(direction, roughness) * specularVisibility;
    reflected = lerp(reflected, screenHit.rgb, screenHit.a);
    if (RayEffect(2u)) {
        const float weight = 1.0f - smoothstep(0.25f, 0.85f, roughness);
        if (weight > 0.0f && denoisedSpec.w > 0.0f) {
            reflected = lerp(reflected, denoisedSpec.rgb, weight);
        } else if (weight > 0.0f) {
            const float3 origin = BiasRayOrigin(position, normal, direction);
            const float4 reflectedRay =
                TraceRayRadiance(origin, direction, roughness, uint(gScene.rayOptions.z));
            reflected = lerp(reflected, reflectedRay.rgb, weight);
        }
    }
    float3 specularWeight = fresnel;
    if (useIbl) {
        const float2 brdf =
            SampleLvlTex2D(gBrdfLut, gSamplerTrilinearClamp, float2(nv, roughness), 0.0f).rg;
        specularWeight = f0 * brdf.x + brdf.y;
    }
    return diffuseWeight * irradiance + reflected * specularWeight;
}

#endif
