# 레이 조명과 볼류메트릭 포그

## 씬의 점광원

LuxEditor의 **추가 → 점광원**으로 독립 광원을 만든다. 선택한 엔티티에 직접 붙이려면 **컴포넌트 추가 → 점광원**을 사용한다. 속성 패널에서 색, 강도, 반경과 그림자를 조절할 수 있다. **조명 켜기**를 해제해도 속성은 보존된다.

광원의 위치는 엔티티의 월드 원점이다. 차량의 전조등처럼 오프셋이 필요하면 별도 광원 엔티티를 차량의 자식으로 두고 로컬 위치를 설정한다. 부모의 크기는 위치에 반영되며 반경은 월드 미터 단위로 유지된다. 자세한 필드는 [씬 JSON 형식](StructuredFileFormats.md#점광원)을 참고한다.

LuxEditor 뷰포트, LuxPlayer와 새 프로젝트 템플릿은 같은 `Scene::MakeRenderView`를 사용한다. 이 함수는 씬의 3D 설정에서 에셋 경로를 씬 파일 기준으로 해석하고, 노출과 카메라 위치로 고른 `Scene::ResolvePointLights` 결과를 `SceneRenderView` 하나에 담는다. 설치 SDK 소비자가 직접 3D 패스를 구성할 때도 같은 함수를 사용하면 점광원이나 노출을 빠뜨리지 않는다.

```cpp
Renderer3D::BeginScene(camera, scene.MakeRenderView(camera));
scene.OnRender3D();
Renderer3D::EndScene();
```

씬 없이 직접 구성할 때는 `SceneRenderView(settings, exposure, lights, coastalWater)`를 만든다. 생성자는 `explicit`이므로 설정만 넘겨 노출과 광원이 빠진 뷰가 암묵적으로 만들어지지 않는다. 기존 `BeginScene(camera, settings, exposure, lights...)`와 `BeginScene(camera, light, lights)` 오버로드는 설치 SDK 사용자 코드의 호환을 위해 남겨 두었지만 `[[deprecated]]`로 표시했고 같은 프레임을 그린다. `SceneRenderView::Unlit(light, lights)`는 이전 방향광 오버로드처럼 그림자, IBL, 톤 매핑을 끈 뷰를 만든다.

비활성 광원, 색이 완전히 검은 광원, 강도가 0인 광원은 슬롯을 사용하지 않는다. 유효한 광원이 16개 이하면 엔티티 ID 순서를 유지한다. 16개를 넘으면 `Renderer3D::SelectPointLights`가 관찰 위치, 강도, 밝기와 반경에 따라 선별한다. 직접 구성한 `SceneRenderView::pointLights` 목록은 전달 순서를 유지한다.

## UTC 시각으로 태양과 직사광 계산하기

`<LuxEngine/Environment/Atmosphere.hpp>`에서 [PR #92의 태양 계산](https://github.com/panda0042/LuxEngine/commit/43f06b529b19c0e850efaa99afefe30766ffe405)을 독립적으로 사용할 수 있다. `SolarDirection`은 [NOAA 태양 위치 근사식](https://gml.noaa.gov/grad/solcalc/solareqns.PDF)으로 대기 굴절을 적용하기 전의 태양 중심을 계산한다. 관측자에서 태양을 향하는 단위 벡터이며 동쪽은 +X, 위쪽은 +Y, 북쪽은 −Z다. 방향광의 `sun.direction`에는 빛이 진행하는 반대 방향을 넣는다.

위도는 북위가 양수이며 −90°부터 90°까지, 경도는 동경이 양수이며 −180°부터 180°까지다. 현지 날짜와 시각을 먼저 UTC로 바꾼다. `dayOfYear`는 UTC 1월 1일부터 1로 세고 `leapYear`가 참일 때만 366일을 허용한다. `utcHours`는 0 이상 24 미만이며 소수 부분은 한 시간의 비율이다. 다음 예는 평년 6월 21일 서울의 낮 12시 30분을 UTC 03시 30분으로 입력한다.

```cpp
const auto towardSun = LuxEngine::SolarDirection({37.5665, 126.978, 172, 3.5});
LuxEngine::Render3DSettings settings;
settings.dynamicAtmosphere = true;
settings.atmosphereSolarIrradiance = 22.f;
settings.sun.direction = towardSun * -1.;
settings.sun.intensity = settings.atmosphereSolarIrradiance;
settings.sun.color = LuxEngine::AtmosphereSolarTransmittance(towardSun, 2., settings.aerosolDensity);
```

`AtmosphereSolarTransmittance`는 `BakeAtmospherePanorama`와 같은 대기 모델에서 직사광의 선형 RGB 투과율을 구한다. 지구에 가려진 방향은 세 채널 모두 0이다. 방향 벡터 길이는 10⁻⁶부터 10⁶까지, 관측 고도는 0부터 100,000m까지, 에어로졸 밀도는 0부터 10까지 허용한다. 두 함수 모두 범위를 벗어나거나 유한하지 않은 입력에 `std::invalid_argument`를 던진다.

두 함수는 씬 설정을 변경하지 않는다. 예제처럼 대기 상단 광량은 그대로 두고 직사광에만 투과율을 한 번 적용한다. 이미 지표에서 측정한 직사광을 사용한다면 이 보정을 생략한다.

## 점광원과 스포트라이트

`PointLight`는 기본적으로 기존 상대 강도와 반경 감쇠를 사용한다. `LocalLightUnits::Candela`를 선택하면 광도를 `physicalCamera.luminanceScale`로 나누고 거리의 제곱에 반비례하도록 감쇠한다. 광원에서 0.1m 이내의 거리는 0.1m로 제한하고, 반경에 가까워질수록 0까지 부드럽게 줄인다. 단위와 거리 감쇠는 [Khronos의 점광원 모델](https://github.com/KhronosGroup/glTF/blob/main/extensions/2.0/Khronos/KHR_lights_punctual/README.md)을 참고했다.

아래 설정은 높이 5m에서 아래쪽으로 빛을 비춘다. 각도는 축과 원뿔 표면 사이의 반각이며 단위는 도다. 안쪽 30도까지는 중심과 같은 광도를 사용하고, 30도에서 65도 사이에서는 점차 어두워진다.

```cpp
LuxEngine::PointLight lamp;
lamp.position = {0, 5, 0};
lamp.radius = 26;
lamp.units = LuxEngine::LocalLightUnits::Candela;
lamp.intensity = 18000;
lamp.direction = {0, -1, 0};
lamp.innerConeDegrees = 30;
lamp.outerConeDegrees = 65;
settings.localLights.push_back(lamp);
```

두 각도가 모두 0이면 전 방향 점광원이다. 스포트라이트는 0이 아닌 유한한 방향 벡터와 0도 이상 90도 이하의 반각이 필요하다. 안쪽 반각이 바깥쪽보다 크면 씬 설정을 거부한다.

`Render3DSettings::localLights`는 씬의 `settings.render3d.local_lights`에 저장한다. 기존 씬에는 빈 목록을 적용한다. 한 패스에서 최대 16개를 사용하며 `SceneRenderView::pointLights`에 전달된 광원을 먼저 배정한다. 엔티티에서 선별한 광원도 이 목록에 들어간다. 남은 슬롯은 설정의 순서대로 채우고 제외한 수를 `droppedPointLights`로 확인한다. 그림자 요청은 각 광원의 `castsShadow`로 제어한다. Forge ABI 45를 사용하므로 엔진, 렌더러와 셰이더를 함께 배포한다.

## 실시간 GPU 렌더링

방향광 레이 그림자는 `shadowLightAngularRadius`가 0이면 태양 중심으로 한 번 질의한다. 양수이면 1차 표면에서 태양 원반의 피복률을 구한다. 래스터 그림자와 중심 광선이 모두 완전히 밝으면 추가 질의를 생략한다. 그 외에는 중심과 바깥쪽 네 표본을 검사하고 밝고 어두운 표본이 섞일 때만 내부 20개를 더 검사한다. 넓은 반그림자가 많을수록 비용이 커진다. 2차 표면의 방향광과 점광원은 단일 가시성 검사를 유지한다. 래스터 그림자의 기본 3×3 비교 필터는 텍셀 경계에서 연속적인 이차 가중치를 사용한다.

레이 반사·간접광을 켠 경우에도 주 표면의 유전체 굴절률과 반사색, 거칠기별 다중 산란 보정 및 잎 뒷면 투과를 래스터 환경광과 같은 방식으로 계산한다. `Forge_ray_traced_lighting`은 반사 광선의 혼합 비율이 0인 거친 표면에서 두 출력이 일치하는지 확인한다.

Direct3D 12의 DXR 1.1 및 Vulkan 레이 쿼리를 지원하는 장치는 `GpuDevice::GetInfo().rayTracing`을 반환한다. `Render3DSettings::rayTracing`에서 방향광 그림자, 반사, 수면 굴절과 간접 확산광을 각각 활성화할 수 있다. `waterReflections`는 물 재질에만 하드웨어 반사를 적용한다. 광선은 카메라 상대 좌표의 The Forge BLAS와 TLAS를 순회한다. 메시 BLAS는 정점이나 인덱스가 갱신될 때까지 재사용하며, 씬을 그릴 때 현재 인스턴스의 TLAS를 만든다. 캡처에서 화면 밖 가림체와 반사체도 확인할 수 있다.

DXR에서 가시성과 가장 가까운 교차점을 구할 때는 삼각형을 불투명으로 처리하고 절차적 도형을 제외한다. 이 조건에서는 셰이더가 직접 판정할 후보가 없으므로 The Forge 쿼리 매크로에서 호출하는 첫 `Proceed()`로 순회가 끝난다. 광선 수와 교차 거리, 인스턴스 마스크는 유지한다. 비불투명 삼각형이나 절차적 도형을 직접 판정하도록 바꿀 때는 [Microsoft DXR의 인라인 광선 순회 규칙](https://microsoft.github.io/DirectX-Specs/d3d/Raytracing.html#inline-raytracing)에 맞춰 후보 처리 반복문도 복원해야 한다. Vulkan은 기존 순회 방식을 사용한다.

알파 마스크 재질은 텍스처의 모든 밉과 모든 텍셀의 알파가 255이거나 기본색 텍스처가 없고, 인덱스가 가리키는 모든 정점의 알파와 재질 알파를 곱한 값이 임계값 이상일 때 불투명 교차 대상으로 등록한다. 일부만 덮인 텍스처는 메시 전체가 가림체가 되는 것을 막기 위해 제외한다.

기본 설정에서는 `reflections`가 수면 반사에도 적용된다. `inheritWaterReflections`를 끄면 `waterReflections`로 수면 반사를 독립적으로 제어한다. 일반 수면의 `Material3D::specularAntialiasing`을 켜면 거칠기와 입사각에 따라 정반사 방향 주변의 대칭 광선 두 개를 사용한다. 광선별로 기하 반사와 환경 반사의 차이를 평균하고 기존 환경 반사에 합성한다.

인스턴스 재질·변환 메타데이터 버퍼는 프레임 슬롯과 3D 패스별로 재사용한다. GPU가 슬롯의 이전 프레임을 끝낸 뒤에만 덮어쓰며, 용량이 부족하면 버퍼를 늘린다. 완료된 프레임 60개 동안 쓰지 않은 버퍼는 해제한다. 프레임 통계의 `rayInstanceBufferAllocations`와 `rayInstanceBufferReuses`는 메타데이터 버퍼를, `accelerationStructureBuilds`는 BLAS와 TLAS 빌드를 집계한다. `GpuDeviceConfig::disableRayInstancePool`을 활성화하면 프레임마다 메타데이터 버퍼를 새로 만들어 재사용 모드와 비교할 수 있다.

Direct3D 12에서는 같은 슬롯과 패스의 TLAS 결과 버퍼, 빌드용 임시 버퍼, 인스턴스 설명 버퍼도 재사용한다. GPU의 이전 작업이 끝났고 인스턴스 수와 빌드 옵션이 같을 때만 적용한다. 매번 현재 변환, 인스턴스 ID, 마스크와 BLAS 주소를 기록하고 TLAS 전체를 다시 빌드한다. 따라서 카메라와 물체의 이동, 메시 교체가 즉시 반영되며 빌드 횟수는 그대로다.

인스턴스 수가 바뀌거나 갱신에 실패하면 해당 패스의 TLAS를 새로 할당한다. 메타데이터 용량은 별도로 관리한다. 60프레임 동안 사용하지 않은 슬롯은 메타데이터와 TLAS 메모리를 함께 반납한다. `disableRayInstancePool`은 두 종류의 재사용을 모두 끈다. Vulkan은 기존처럼 각 씬의 TLAS를 제출 완료 후 해제한다.

인덱스 수가 원본 정점 수의 두 배 이상인 메시에서는 삼각형 속성을 기록할 때 정점마다 법선과 색을 한 번씩 압축한다. 같은 호출 안에서 이 값을 다시 사용하고, 다음 갱신에서는 새 정점으로 계산한다. 이 최적화는 삼각형별 면 법선, UV 밀도, 가속 구조 갱신을 그대로 유지한다.

광선이 맞은 삼각형의 법선·색·UV는 최대 200만 개의 삼각형을 담는 공유 버퍼에 저장한다. 정점이나 인덱스가 바뀌면 이전 구간은 마지막으로 참조한 프레임의 GPU 작업이 끝난 뒤에 재사용한다. 같은 프레임에 이미 기록한 패스도 보호한다. 빈 구간과 버퍼 끝에 연속 공간이 부족하면 CPU에 보관한 원본 정점과 인덱스로 새 버퍼를 채우고 이전 버퍼는 GPU 작업이 끝날 때까지 유지한다.

`GpuFrameStats`의 `rayTriangleBufferAllocations`는 프레임 중 삼각형 속성 버퍼를 새로 할당한 횟수, `rayTriangleRangeReuses`는 반환된 구간을 다시 쓴 횟수다. 기존 BLAS를 그대로 쓰는 캐시 적중은 두 값에 포함되지 않는다. `rayTriangleBudgetMisses`는 캐시된 삼각형 수와 새 요청의 합이 한도를 넘어 건너뛴 요청 횟수다. 이 경우 해당 메시의 래스터 렌더링은 유지되지만 광선 교차 대상에서 빠질 수 있다.

`Renderer3D::BeginScene`에 전달하는 `PointLight`의 `castsShadow`를 켜면 영향 범위 내 표면에서 광원까지 가시성 광선을 사용한다. 장면의 다른 레이 트레이싱 효과와 별개로 동작하며 방향광 섀도우 맵과 함께 사용할 수 있다. 레이 쿼리를 지원하지 않는 장치는 기존 점광원 거리 감쇠를 사용한다.

기본 간접 확산광은 두 개의 코사인 가중 반구 광선을 샘플링하고 레이 결과와 기존 IBL을 혼합한다. Direct3D 12에서 `rayTracing.indirectDiffuse`와 `rayTracing.denoiser`를 함께 켜고 `indirectStrength`를 양수로 지정하면 균형 모드를 사용한다. 새로 계산하는 픽셀마다 광선 하나를 추적하고 같은 2×2 픽셀에서 법선, 거리와 접평면이 비슷한 이웃의 입사광을 섞는다. 이웃이 없으면 해당 픽셀의 표본만 쓴다. 시간 재구성을 사용하지 않을 때는 정지 화면에서 같은 위치의 광선 방향이 유지된다.

TAA 또는 DLSS가 동작하는 첫 번째 3D 패스에서는 불투명 표면의 간접광과 표면 정보를 별도로 누적한다. 입사광을 현재 재질에 적용하기 전에 저장하므로 최종 색상 및 수면 반사 이력과 독립적이다. 이전 프레임과 현재 프레임에 각각 RGBA16F 두 장을 사용한다. 내부 해상도 기준 픽셀당 합계 32바이트이며, 1280×720에서 약 28.1 MiB다. 60프레임 동안 사용하지 않은 타깃은 GPU 작업 완료 시점에 맞춰 반환한다.

- 이전 카메라의 행렬을 현재 카메라 상대 원점에 맞추고 움직임을 추적하는 물체에는 이전 모델 변환을 적용한다. 화면 밖으로 벗어나거나 표면 ID, 깊이 또는 법선이 맞지 않으면 새 표본을 쓴다. 바람이나 스키닝에 의한 정점별 변형을 완전히 복원하지는 않는다.
- 유효한 이력이 있으면 2×2 묶음을 번갈아 갱신한다. 직전 갱신을 건너뛴 표본은 다시 추적한다. 새 표본은 최대 5의 누적 가중치로 혼합한다.
- 뷰 변경, 카메라 컷, 큰 투영 변화, 내부 해상도 전환, 간접광 강도와 레이 설정 변경, 방향광 및 환경색 변경 시 이력을 폐기한다. 이력 자원을 준비하지 못하면 기존 공간 필터를 사용한다. `LUX_FORGE_DIAG_DISABLE_DIFFUSE_HISTORY=1`로 이력만 끈 상태를 비교할 수 있다.
- 점광원 수나 그림자 설정이 바뀌면 이전 간접광을 버린다. 제출 순서가 같은 광원끼리 반경과 채널별 색상·강도 곱을 비교해 전후 큰 값의 1/8을 넘게 변하거나, 두 반경 중 작은 값의 1/8을 넘게 이동한 경우에도 이력을 초기화한다. 카메라 원점 이동량을 보정해 정지한 광원이 카메라를 따라 움직이는 것으로 판정하지 않는다. 이 판정은 화면 전체에 적용되므로 광원 목록이 자주 바뀌는 뷰에서는 누적 효과가 줄 수 있다.
- 화면 공간 조명용 불투명 깊이를 이미 그린 프레임에서는 DXR 장면의 깊이 버퍼를 해당 결과로 초기화한다. 같은 정점과 가림 마스크를 쓰는 표면에서 앞쪽 물체에 가려진 픽셀을 일찍 제외할 수 있다.

`GpuFrameStats`의 `rayDenoiserPasses`는 필터가 적용된 장면, `rayDiffuseResolvePasses`는 간접광 이력을 기록한 패스, `rayDiffuseHistoryPasses`는 이전 이력이 유효해 입력으로 제공된 패스, `rayDepthReusePasses`는 화면 깊이를 재사용한 패스를 센다. 개별 픽셀의 이력 채택률은 집계하지 않는다. Vulkan의 컴퓨트 필터와 지원 범위는 아래에 설명한다.

D3D12에서 일반 반사와 `rayTracing.denoiser`를 함께 사용하면 환경 조명이 있는 비금속 표면은 거칠기 0.24부터 광선 반사를 줄이고 0.48 이상에서 환경 반사로 대체한다. 금속성 0.05부터 0.5까지 기존 반사 가중치로 부드럽게 돌아간다. 이 근사는 거친 비금속에 비친 화면 밖 광원이나 물체를 생략할 수 있다. 수면 반사와 굴절은 기존 경로를 유지한다.

점광원에서 `castsShadow`를 켜면 카메라에서 직접 보이는 표면과 반사·굴절·간접광 광선이 만나는 표면에 가림 검사를 적용한다. 가림 한계는 해당 표면에서 광원까지의 거리다.

반사·굴절의 최대 바운스와 거리는 각각 `maxBounces`, `maxDistance`로 지정한다. 반사·굴절 셰이딩은 삼각형 내부의 히트 위치에서 정점 색과 법선을 보간한다. 굴절 매질의 경계 판단과 광선 원점 오프셋에는 기하 법선을 쓴다. DXR은 패스별 최대 32개 머티리얼 맵을 등록해 피격 UV 또는 삼면 투영 좌표에서 기본색·거칠기·발광을 샘플링한다. 레이 거리와 텍스처 밀도, 입사각을 이용해 밉을 선택한다. DXR 피격 재질은 출력 화면의 한 픽셀에 해당하는 세로 시야각으로 샘플 범위를 추정하고, 직접 보이는 재질과 같은 `textureLodBias`를 적용한다. DLSS 내부 해상도가 낮아져도 그 비율만큼 반사 속 텍스처가 더 흐려지지 않는다. 테이블 밖에 있는 맵과 Vulkan의 기본색·발광 경로는 텍스처 대표색을 사용한다. `LUX_FORGE_DIAG_DISABLE_RAY_MATERIAL_TEXTURES=1`은 DXR에서도 대표색 경로를 선택한다.

수면 굴절의 첫 히트를 화면에 투영한 뒤, 이웃 픽셀의 깊이를 히트 삼각형의 평면과 대조한다. 깊이가 일치하는 샘플을 재사용하고 나머지 가중치는 광선으로 계산한 재질색에 적용한다. 화면 공간 경로와 하드웨어 굴절 경로는 각자의 거리로 물의 흡수를 적용한 뒤 혼합한다. 컴퓨트로 생성한 FFT 정점은 가속 구조의 교차 대상에서 제외되며, FFT 수면에서도 다른 메시를 대상으로 반사와 굴절을 계산할 수 있다. 지원하지 않는 장치에서는 기존 래스터·환경 반사·화면 공간 수면 합성을 사용한다.

`shoreRunup`을 사용하는 해안의 수면 재질에서 `specularAntialiasing`을 활성화하면, 가까운 수면의 레이 반사를 픽셀 면적과 거칠기에 맞는 두 방향으로 샘플링한다. 두 방향은 파도 표면 위로 제한한다. 태양 반짝임에는 픽셀 안의 법선 변화와 잔물결 기울기 분산을 반영한다. 해안에서 수면 반사 전용 시간 필터를 사용하는 경우에는 `waterReflection.temporalAntialiasing`을 활성화한다.

`Render3DSettings::fog`의 `density`가 양수이면 컴퓨트 셰이더가 프러스텀 셀을 따라 투과율과 단일 산란을 누적한다. 방향광과 환경광에 더해 제출한 활성 점광원을 최대 16개까지 계산한다. 점광원의 색과 강도는 셀까지의 거리에 따라 부드럽게 감쇠하고, 반경 밖에서는 영향이 없다. 최종 HDR 이미지와 불투명 또는 수면 깊이로 포그를 합성한다. `rayTracedShadows`를 켜면 방향광이 셀까지 도달하는지를 하드웨어 광선으로 검사한다. 레이 쿼리를 사용할 수 없으면 방향광 섀도우 맵을 사용한다. 점광원 산란은 거리 감쇠만 적용하며 물체에 의한 가림 계산은 방향광 경로에 적용된다.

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

샘플에서 효과를 켜고 끄며 비교할 수 있다. [Aster Ridge](Samples.md#aster-ridge)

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
