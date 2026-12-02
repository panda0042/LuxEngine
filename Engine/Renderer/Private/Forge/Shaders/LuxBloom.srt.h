#ifndef LUX_BLOOM_SRT_H
#define LUX_BLOOM_SRT_H

STRUCT(LuxBloomData) {
    DATA(float4, frameSize, None);
    DATA(float4, reducedSize, None);
    DATA(float4, inputSize, None);
    DATA(float4, options, None);
    DATA(float4, colorGrading, None);
};

BEGIN_SRT(LuxBloomSrt)
BEGIN_SRT_SET(Persistent)
DECL_CBUFFER(Persistent, CBUFFER(LuxBloomData), gBloom)
DECL_TEXTURE(Persistent, Tex2D(float4), gBloomInput)
DECL_TEXTURE(Persistent, Tex2D(float4), gBloomImage)
DECL_TEXTURE(Persistent, Tex2D(float4), gBloomCoarse)
DECL_TEXTURE(Persistent, Tex2D(float4), gBloomCoarsest)
END_SRT_SET(Persistent)
END_SRT(LuxBloomSrt)

#endif
