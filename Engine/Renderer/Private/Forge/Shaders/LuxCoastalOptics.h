#ifndef LUX_COASTAL_OPTICS
#define LUX_COASTAL_OPTICS

float SubmergedRay(float3 ray) {
    const float nearZ = gScene.up.w / min(gScene.right.w, -1e-6f);
    const float distance = nearZ / max(.05f, dot(ray, gScene.forward.xyz));
    const float slope = dot(ray.xz, gScene.coastalView.xy) - ray.y;
    const float depth = gScene.coastalView.z + distance * slope;
    const float width = clamp(1.5f * distance * gScene.frameSize.w, .0004f, .006f);
    return smoothstep(-width, width, depth);
}

float3 CoastalScattering(float3 ray) {
    const float sunCosine = saturate(dot(ray, -gLights.direction.xyz));
    const float depth = max(0.0f, gScene.coastalView.z);
    const float forward = pow(sunCosine, 6.0f) * saturate(-gLights.direction.y);
    const float illumination = (.92f + .24f * ray.y + .48f * forward) * exp(-.12f * depth);
    return gScene.coastalScatter.rgb * illumination;
}

float3 WaterPathRadiance(float3 radiance, float3 ray, float distance) {
    const float3 transmission = exp(-gScene.coastalExtinction.rgb * max(distance, 0.0f));
    return lerp(CoastalScattering(ray), radiance, transmission);
}

#endif
