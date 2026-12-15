#ifndef LUX_TERRAIN_LOD_H
#define LUX_TERRAIN_LOD_H

float TerrainHeightOffset(float4 data, float2 cameraDelta) {
    if (data.x >= 0.0f)
        return 0.0f;
    return data.y * smoothstep(data.z, data.w, length(cameraDelta));
}
#endif
