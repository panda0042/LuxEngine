# 레이 조명과 볼류메트릭 포그

## 실시간 GPU 렌더링

Direct3D 12의 DXR 1.1 및 Vulkan 레이 쿼리를 지원하는 장치는 `GpuDevice::GetInfo().rayTracing`을 반환한다. `Render3DSettings::rayTracing`에서 방향광 그림자, 반사, 수면 굴절과 간접 확산광을 각각 활성화할 수 있다. `waterReflections`는 물 재질에만 하드웨어 반사를 적용한다. 광선은 카메라 상대 좌표의 The Forge BLAS와 TLAS를 순회한다. 메시 BLAS는 정점이나 인덱스가 갱신될 때까지 재사용하며, 씬을 그릴 때 현재 인스턴스의 TLAS를 만든다. 캡처에서 화면 밖 가림체와 반사체도 확인할 수 있다.

기본 설정에서는 `reflections`가 수면 반사에도 적용된다. `inheritWaterReflections`를 끄면 `waterReflections`로 수면 반사를 독립적으로 제어한다. 일반 수면의 `Material3D::specularAntialiasing`을 켜면 거칠기와 입사각에 따라 정반사 방향 주변의 대칭 광선 두 개를 사용한다. 광선별로 기하 반사와 환경 반사의 차이를 평균하고 기존 환경 반사에 합성한다.

인스턴스 재질·변환 메타데이터 버퍼는 프레임 슬롯과 3D 패스별로 재사용한다. GPU가 슬롯의 이전 프레임을 끝낸 뒤에만 덮어쓰며, 용량이 부족하면 버퍼를 늘린다. 완료된 프레임 60개 동안 쓰지 않은 버퍼는 해제한다. 프레임 통계의 `rayInstanceBufferAllocations`와 `rayInstanceBufferReuses`는 메타데이터 버퍼를, `accelerationStructureBuilds`는 BLAS와 TLAS 빌드를 집계한다. 기기 초기화 전에 `LUX_FORGE_DIAG_DISABLE_RAY_INSTANCE_POOL=1`을 지정하면 프레임마다 메타데이터 버퍼를 새로 만들어 재사용 모드와 비교할 수 있다.

`Renderer3D::BeginScene`에 전달하는 `PointLight`의 `castsShadow`를 켜면 영향 범위 내 표면에서 광원까지 가시성 광선을 사용한다. 장면의 다른 레이 트레이싱 효과와 별개로 동작하며 방향광 섀도우 맵과 함께 사용할 수 있다. 레이 쿼리를 지원하지 않는 장치는 기존 점광원 거리 감쇠를 사용한다.

간접 확산광은 두 개의 코사인 가중 반구 광선을 샘플링하고 레이 결과와 기존 IBL을 혼합한다. 반사·굴절의 최대 바운스와 거리는 각각 `maxBounces`, `maxDistance`로 지정한다. 반사·굴절 셰이딩은 삼각형 내부의 히트 위치에서 정점 색과 법선을 보간한다. 굴절 매질의 경계 판단과 광선 원점 오프셋에는 기하 법선을 쓴다. DXR은 패스별 최대 32개 머티리얼 맵을 등록해 피격 UV 또는 삼면 투영 좌표에서 기본색·거칠기·발광을 샘플링한다. 레이 거리와 텍스처 밀도, 입사각을 이용해 밉을 선택한다. 테이블 밖에 있는 맵과 Vulkan의 기본색·발광 경로는 텍스처 대표색을 사용한다. `LUX_FORGE_DIAG_DISABLE_RAY_MATERIAL_TEXTURES=1`은 DXR에서도 대표색 경로를 선택한다.

수면 굴절의 첫 히트를 화면에 투영한 뒤, 이웃 픽셀의 깊이를 히트 삼각형의 평면과 대조한다. 깊이가 일치하는 샘플을 재사용하고 나머지 가중치는 광선으로 계산한 재질색에 적용한다. 화면 공간 경로와 하드웨어 굴절 경로는 각자의 거리로 물의 흡수를 적용한 뒤 혼합한다. 컴퓨트로 생성한 FFT 정점은 가속 구조의 교차 대상에서 제외되며, FFT 수면에서도 다른 메시를 대상으로 반사와 굴절을 계산할 수 있다. 지원하지 않는 장치에서는 기존 래스터·환경 반사·화면 공간 수면 합성을 사용한다.

`shoreRunup`을 사용하는 해안의 수면 재질에서 `specularAntialiasing`을 활성화하면, 가까운 수면의 레이 반사를 픽셀 면적과 거칠기에 맞는 두 방향으로 샘플링한다. 두 방향은 파도 표면 위로 제한한다. 태양 반짝임에는 픽셀 안의 법선 변화와 잔물결 기울기 분산을 반영한다. 해안에서 수면 반사 전용 시간 필터를 사용하는 경우에는 `waterReflection.temporalAntialiasing`을 활성화한다.

`Render3DSettings::fog`의 `density`가 양수이면 컴퓨트 셰이더가 프러스텀 셀을 따라 투과율과 단일 산란을 누적한다. 방향광과 환경광에 더해 프러스텀에 걸치는 활성 점광원을 제출 순서대로 최대 8개까지 계산한다. 점광원의 색과 강도는 셀까지의 거리에 따라 부드럽게 감쇠하고, 반경 밖에서는 영향이 없다. 최종 HDR 이미지와 불투명 또는 수면 깊이로 포그를 합성한다. `rayTracedShadows`를 켜면 방향광이 셀까지 도달하는지를 하드웨어 광선으로 검사한다. 레이 쿼리를 사용할 수 없으면 방향광 섀도우 맵을 사용한다. 점광원 산란은 거리 감쇠만 적용하며 물체에 의한 가림 계산은 방향광 경로에 적용된다.

```cpp
LuxEngine::Render3DSettings settings;
settings.rayTracing.shadows = true;
settings.rayTracing.reflections = true;
settings.rayTracing.refractions = true;
settings.rayTracing.indirectDiffuse = true;
settings.fog.density = .04f;
settings.fog.rayTracedShadows = true;
// Pass settings to Renderer3D::BeginScene or Scene::SetSettings.
```

샘플에서 효과를 켜고 끄며 비교할 수 있다. [SampleRayTracing](../samples/RayTracing/README.md)

## ReSTIR, Radiance Cascades와 가상 섀도우 맵

- `rayTracing.restirDirect`는 점광원 후보의 가중 reservoir를 생성한다. 깊이·법선·인스턴스가 맞는 주변 픽셀과 후보를 재표본화하고, 선택한 점광원으로 가시성 광선을 쏜다. 방향광은 기존 별도 경로로 계산한다.
- `rayTracing.restirIndirect`는 한 번 반사된 확산광 후보를 주변 픽셀과 공유하고 선택한 경로를 확인한다. 두 모드는 해상도가 제한된 격자에서 reservoir를 저장한다. `rayTracing.temporalRestir`가 켜져 있으면 이전 뷰로 재투영하고 위치·재질·법선·인스턴스가 일치하는 후보를 재평가한다. 연속 프레임에서 이전 후보가 가질 수 있는 가중치에는 상한이 있다. `rayTracing.denoiser`는 불투명 표면의 확산 간접광과 광택 반사를 필터링한다. 두 옵션은 TAA를 따로 켜지 않아도 작동한다.
- `radianceCascades`는 세 단계의 3D 프로브가 서로 다른 거리 구간의 광선을 추적한다. 먼 구간부터 가시성을 고려해 병합하고, 첫 번째 단계의 방사휘도를 구면조화 계수로 저장해 불투명 재질에서 보간한다. `spacing`과 `strength`로 프로브 간격과 기여도를 정한다. 같은 픽셀에 유효한 ReSTIR GI가 있으면 그 값을 사용한다.
- `virtualShadows`는 방향광 섀도우 맵을 4×4 가상 페이지로 나눈다. 최대 9페이지는 3×3 아틀라스, 10~12페이지는 4×3 아틀라스에 배치한다. 그보다 넓게 덮는 패스는 일반 섀도우 맵에 한 번 렌더링해 같은 해상도를 유지한다. 페이지는 패스마다 다시 배치하며 PCF 탭마다 가상 좌표를 변환한다.

레이 트레이싱 포그, ReSTIR과 Radiance Cascades는 `GpuDevice::GetInfo().rayTracingCompute`가 참인 Vulkan 장치에서 실행한다. 미지원 장치에서는 기존 직접광, 환경광과 섀도우 맵을 사용한다.

## CPU 삼각형 BVH

TriangleRayScene은 월드 좌표의 삼각형과 재질을 복사해 BVH를 만든다. 렌더용 메시로부터 가장 가까운 교차점, 유한한 광선 구간의 가림 여부와 선형 방사휘도를 계산할 수 있다. 이 API는 CPU에서 실행되며 광원·반사 프로브 제작이나 광선 교차의 기준 결과를 계산할 때 사용할 수 있다.

```cpp
#include <LuxEngine/Renderer/Lighting/TriangleRayScene.hpp>
#include <array>
#include <stdexcept>

using namespace LuxEngine;
const std::array<RayTriangle, 1> floor{{{{-4, 0, -4}, {0, 0, 4}, {4, 0, -4}, 0}}};
TriangleRayScene rays;
if (!rays.Build(floor))
    throw std::runtime_error("Invalid ray geometry");
RayLighting lighting;
lighting.directionalIrradiance = {2, 1.8, 1.5};
lighting.environmentRadiance = {.10, .12, .16};
const Vec3 radiance = rays.TraceRadiance({{0, 2, 0}, {0, -1, 0}}, lighting);
```

재질은 선형 기본색, 발광, 금속성, 투과율과 굴절률을 받는다. 직접광은 방향광 하나를 대상으로 가림 광선을 검사한다. 반사는 이상적인 거울 방향으로, 굴절은 공기와 재질의 경계에서 Snell 법칙으로 계산한다. 경계마다 전반사 여부를 검사하며 최대 여덟 번의 바운스를 허용한다. 투과성 재질을 통과하는 그림자와 중첩 매질, 거칠기에 따른 반사 확산은 현재 범위 밖이다.

같은 스냅샷의 읽기 전용 질의는 여러 스레드에서 실행할 수 있다. 메시가 움직이면 호스트에서 새 월드 좌표로 Build를 다시 호출한다. Build는 동시 질의를 마친 뒤 호출한다.

Engine_triangle_ray_scene 검사는 10¹² 월드 좌표의 BVH 교차, 화면 밖 삼각형의 그림자, 두 번 반사된 발광, 비스듬한 입사의 굴절을 검증한다.
