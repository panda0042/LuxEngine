#ifndef LUX_TRIPLANAR_H
#define LUX_TRIPLANAR_H

STRUCT(TriplanarProjection)
{
    DATA(float2, uvX, None);
    DATA(float2, uvY, None);
    DATA(float2, uvZ, None);
    DATA(float3, axisSign, None);
    DATA(float3, weight, None);
    DATA(float3, objectNormal, None);
};

TriplanarProjection TriplanarCoordinates(float3 p, float3 n)
{
    const float3 signN = float3(n.x < 0.0f ? -1.0f : 1.0f, n.y < 0.0f ? -1.0f : 1.0f,
                                n.z < 0.0f ? -1.0f : 1.0f);
    float3 weight = max(abs(n) - 0.12f, 0.0f);
    weight *= weight;
    weight *= weight;
    TriplanarProjection result;
    result.uvX = float2(-signN.x * p.z, p.y);
    result.uvY = float2(p.x, -signN.y * p.z);
    result.uvZ = float2(signN.z * p.x, p.y);
    result.axisSign = signN;
    result.weight = weight / (weight.x + weight.y + weight.z);
    result.objectNormal = n;
    return result;
}

TriplanarProjection MakeTriplanar(float3 position, float3 worldNormal)
{
    const float3x3 model = float3x3(gDraw.model[0].xyz, gDraw.model[1].xyz, gDraw.model[2].xyz);
    const float3 surface = cross(ddy(position), ddx(position));
    const float3 n = SafeDirection(mul(transpose(model), worldNormal),
                                   SafeDirection(surface, float3(0, 1, 0)));
    return TriplanarCoordinates(position * gDraw.projectionOptions.x, n);
}

#define SampleTriplanar(texture, projection)                                                       \
    (SampleMaterial(texture, projection.uvX) * projection.weight.x +                              \
     SampleMaterial(texture, projection.uvY) * projection.weight.y +                              \
     SampleMaterial(texture, projection.uvZ) * projection.weight.z)

float3 TriplanarNormal(TriplanarProjection projection, float3 worldNormal, bool preserveVariance,
                       out(float) variance)
{
    const float3 sampleX = SampleMaterial(gNormalTexture, projection.uvX).xyz * 2.0f - 1.0f;
    const float3 sampleY = SampleMaterial(gNormalTexture, projection.uvY).xyz * 2.0f - 1.0f;
    const float3 sampleZ = SampleMaterial(gNormalTexture, projection.uvZ).xyz * 2.0f - 1.0f;
    variance = preserveVariance ? dot(projection.weight,
        max(0.985f - float3(dot(sampleX, sampleX), dot(sampleY, sampleY), dot(sampleZ, sampleZ)), 0.0f))
        : 0.0f;
    const float3 signs = projection.axisSign;
    const float3 slopeX = float3(0.0f, sampleX.y, -signs.x * sampleX.x) / max(sampleX.z, 0.3f);
    const float3 slopeY = float3(sampleY.x, 0.0f, -signs.y * sampleY.y) / max(sampleY.z, 0.3f);
    const float3 slopeZ = float3(signs.z * sampleZ.x, sampleZ.y, 0.0f) / max(sampleZ.z, 0.3f);
    const float3 slope = slopeX * projection.weight.x + slopeY * projection.weight.y +
                         slopeZ * projection.weight.z;
    const float3 n = projection.objectNormal;
    const float3 detail = n + gDraw.materialOptions.x * (slope - n * dot(n, slope));
    const float3x3 model = float3x3(gDraw.model[0].xyz, gDraw.model[1].xyz, gDraw.model[2].xyz);
    const float3x3 cofactors = float3x3(cross(model[1], model[2]), cross(model[2], model[0]),
                                        cross(model[0], model[1]));
    const float det = dot(model[0], cofactors[0]);
    return abs(det) > 1e-10f ? SafeDirection(mul(cofactors, detail) / det, worldNormal) : worldNormal;
}

#endif
