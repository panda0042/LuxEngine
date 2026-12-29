#ifndef LUX_SKIN_SRT_H
#define LUX_SKIN_SRT_H
#if defined(DIRECT3D12) && (defined(__cplusplus) || defined(LUX_SKIN_BATCH))
#define LUX_SKIN_BATCH_SIZE 16
BEGIN_SRT(LuxSkinBatchSrt)
BEGIN_SRT_SET(Persistent)
#ifdef __cplusplus
DECL_ARRAY_RWBUFFERS(Persistent, Buffer(float4), gSkinSeeds, LUX_SKIN_BATCH_SIZE)
DECL_ARRAY_RWBUFFERS(Persistent, Buffer(float4), gSkinPalettes, LUX_SKIN_BATCH_SIZE)
#else
DECL_BUFFER(Persistent, Buffer(float4), gSkinSeeds[LUX_SKIN_BATCH_SIZE])
DECL_BUFFER(Persistent, Buffer(float4), gSkinPalettes[LUX_SKIN_BATCH_SIZE])
#endif
DECL_ARRAY_RWBUFFERS(Persistent, RWByteBuffer, gSkinOutputs, LUX_SKIN_BATCH_SIZE)
END_SRT_SET(Persistent)
END_SRT(LuxSkinBatchSrt)
#endif
#ifndef LUX_SKIN_BATCH
BEGIN_SRT(LuxSkinSrt)
BEGIN_SRT_SET(Persistent)
DECL_BUFFER(Persistent, Buffer(float4), gSkinSeed)
DECL_BUFFER(Persistent, Buffer(float4), gSkinPalette)
DECL_RWBUFFER(Persistent, RWByteBuffer, gSkinOutput)
END_SRT_SET(Persistent)
END_SRT(LuxSkinSrt)
#endif
#endif
