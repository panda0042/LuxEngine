#ifndef LUX_VISIBILITY_SRT_H
#define LUX_VISIBILITY_SRT_H
BEGIN_SRT(LuxVisibilitySrt)
BEGIN_SRT_SET(Persistent)
DECL_BUFFER(Persistent, Buffer(uint4), gCullInput)
DECL_BUFFER(Persistent, Buffer(LuxDraw), gCullDraws)
DECL_RWBUFFER(Persistent, RWBuffer(uint), gCullIndices)
DECL_RWBUFFER(Persistent, RWBuffer(uint), gCullArguments)
END_SRT_SET(Persistent)
END_SRT(LuxVisibilitySrt)
#endif
