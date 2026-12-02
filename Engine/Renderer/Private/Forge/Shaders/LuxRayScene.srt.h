#ifndef LUX_RAY_SCENE_SRT_H
#define LUX_RAY_SCENE_SRT_H

#include "LuxRayMaterialTypes.h"

#define LUX_RAY_BINDINGS
BEGIN_SRT(LuxRaySceneSrt)
#include "LuxSceneBindings.h"
END_SRT(LuxRaySceneSrt)
#undef LUX_RAY_BINDINGS

#endif
