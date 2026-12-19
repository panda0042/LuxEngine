# 워터 표면

`WaterSurface`는 XZ 평면의 격자에 Gerstner 파를 적용한다. 수평·수직 변위를 계산하고 접선의 외적에서 법선을 구한다. 렌더링과 부력 계산은 동일한 파형을 사용한다. 위치와 회전은 그릴 때 넘긴 모델 변환으로 설정하며, 수위 조회 좌표와 결과는 수면의 로컬 공간을 기준으로 한다.

### 잔물결과 수면 반사

`WaterMaterial3D::rippleStrength`가 양수이면 공용 수면 셰이더가 서로 다른 여덟 파장 대역으로 잔물결 법선을 만든다. 대역별로 주변 표본의 진폭과 위상을 부드럽게 섞어 연속적인 사선 무늬를 줄인다. 풍향이 파동의 진행 방향과 직각에 가까워지면 양방향 진행파를 섞는다. 표면 좌표의 주기는 256m, 날씨 시계의 주기는 4096초다.

화면에서 구분할 수 없는 잔물결은 표면의 거칠기에 반영한다. `Material3D::specularAntialiasing`을 켠 일반 수면에서는 법선과 빛의 반각 벡터가 한 픽셀에서 변하는 정도를 이용해 햇빛의 반짝임을 필터링한다. 해안 쇄파 전용 반사 처리는 유지한다. 잔물결 강도를 0으로 두면 미세 파형은 생략되며 수면 메시의 큰 파도는 유지된다. 이 세부 표현은 물리 높이와 부력 계산에 영향을 주지 않는다.

`Forge_environment_quality`는 GPU에서 수면의 월드 법선을 캡처해 여러 가로·세로 주사선의 주파수별 에너지를 측정한다. 단일 주파수에 몰리는 비율과 법선 변화의 실효값을 함께 검사한다. 또한 원점 이동, 시계 주기, 강도 복원 및 풍향 변화를 검사한다. `Forge_water_composite`와 `Forge_ocean_fft`에서 수심, 굴절과 수면 움직임도 확인한다.

```cpp
#include <LuxEngine/Renderer/Water/WaterSurface.hpp>
#include <array>
#include <stdexcept>

LuxEngine::WaterSurface water;
const std::array<LuxEngine::WaterWave, 2> waves{{
    {{1, 1}, .035, 2, 1.2},
    {{1, -2}, .012, .8, .9},
}};
if (!water.Configure({{12, 20}, 40, 64, .2}, waves))
    throw std::runtime_error("Invalid water settings");

// 프레임을 시작한 뒤 3D 씬에 수면을 제출하기 전에 호출한다.
if (!water.SetTime(elapsedSeconds) || !water.SyncGpu(device))
    throw std::runtime_error("Could not update the water surface");

renderer.BeginScene(camera, LuxEngine::SceneRenderView(renderSettings, exposure));
renderer.DrawMesh(water.GetMesh(), LuxEngine::Mat4::Identity(),
                  LuxEngine::WaterSurface::MakeMaterial());
renderer.EndScene();
```

각 파형의 방향, 진폭, 파장, 진행 속도, 위상, 가파른 정도를 설정한다. 각 격자 행의 중심 X 좌표를 넘기면 구부러진 수로도 만들 수 있다. 격자는 각 축 최대 256구간이며 파형은 최대 네 개다. `Sample(x, z)`는 변위가 적용된 위치를 역으로 풀어 현재 시각의 높이·법선·흐름 속도와 파봉 거품을 반환한다. 수면 범위 밖이면 빈 값을 반환한다. 물체가 잠긴 깊이와 수면 속도를 사용해 부력·감쇠를 계산할 수 있다. 허용 가능한 총 가파름을 제한해 파형이 접히거나 한 지점에 둘 이상의 수위가 생기는 것을 방지한다.

기본 재질은 금속성 0, 낮은 거칠기, 물의 굴절률에 가까운 1.333을 사용한다. 수평 변위의 야코비안 행렬식이 줄어드는 구간에서 파봉 거품을 만들고, 거품 강도를 정점 알파에 저장해 워터 패스로 전달한다. 정점 알파 1은 거품이 없는 표면을 뜻한다.

물 재질의 `albedoColor.w`는 물을 통과할 때 흡수될 수 있는 빛의 최대 비율이다. `0`은 흡수를 없애고 `1`은 흡수 계수와 통과 거리로 계산한 감쇠를 모두 적용한다. 굴절, 프레넬 반사, 정점 알파로 표현한 파봉 거품은 이 값과 독립적으로 계산한다.

해안 모드에서 수면 위의 굴절 광선이 아래쪽 기하를 만나지 않으면 물의 산란색을 투과 배경으로 사용한다. 수면 아래로 굴절된 위치에 실제 물체가 있으면 해당 물체의 색을 샘플링한다.

워터 패스는 불투명 장면의 HDR 색과 깊이를 읽고 화면 공간 굴절과 수심을 계산한다. 수심에 따른 채널별 흡수에는 Beer–Lambert 법칙을 적용하고 프레넬 반사로 HDRI와 굴절 색상을 합성한다. 얕은 곳에는 해안 거품을, 등진 조명에는 얕은 산란 효과를 추가한다. 화면 밖 물체의 굴절이나 기하 반사에는 별도 렌더링이 필요하다.

Forge는 물이 보이는 프레임에서 불투명 씬의 색과 깊이를 수면 합성의 입력으로 보존한다. 화면 공간 굴절과 레이 트레이싱 결과의 화면 재투영은 색상 보간에 쓰는 네 픽셀의 깊이를 각각 확인한다. 수면 앞 물체와 다른 깊이 계층의 픽셀을 제외하고, 남은 픽셀의 가중치를 정규화한다. 프레넬 반사는 환경 큐브맵에서 샘플링한다. Beer–Lambert 감쇠는 광선이 물을 지나가는 거리에 적용하며, 수중 카메라에서 수면 밖을 볼 때는 카메라에서 수면까지의 거리를 사용한다. 얕은 영역의 해안 거품과 파봉의 전방 산란 근사도 함께 계산한다. 수면 합성 후 일반 반투명 재질을 그린다.

수면 노멀 맵은 RGB로 접선 공간 법선을 지정한다. 알파는 해안과 파봉 거품의 세부 강도를 조절하며, 1이면 격자에서 계산한 거품 강도를 그대로 사용한다.

### 모래 해안과 입수

`CoastalWaterFrame::shorelineLevel`을 지정하면 평면 해안에서 수중 광학을 활성화한다. `shoreRunup`은 양수, `breakerHeight`는 0이어야 하며 곡선 해안인 `arc`와 동시에 지정할 수 없다. 기준 수위는 월드 높이다. `optics.cameraWaveHeight`는 카메라 XZ에서 기준 수위에 더할 파고이며 `cameraSlope`는 X, Z 방향의 수면 높이 편미분이다. 수면 경계에서 근평면의 광선마다 물에 잠겼는지 판별한다. `extinction`은 미터당 RGB 소광 계수, `scatterColor`는 선형 RGB 산란색이다. 수중 배경, 불투명 표면, 수면 뒷면이 같은 산란 모델을 사용한다. 물속에서는 공기용 체적 안개의 밀도를 낮춰 이중 감쇠를 피한다.

가까운 굴절 경로는 화면에 투영한 광선과 불투명 깊이의 교차점을 반복해서 좁힌다. 화면 경계에서는 굴절 변위를 완만하게 제한한다. 화면에 없는 물체나 가려진 뒷면을 복원할 수는 없다. 수중 빛무늬는 여러 방향 파동의 곡률로 집광을 근사한다. `SceneLayerPass`는 레이어의 `Prepare`를 호출하기 전에 `SetView`로 해당 프레임의 카메라를 전달한다.

`ShoreFilmGrid`는 X가 가장 빨리 변하는 행 우선 격자다. `Configure`에는 열 수, 행 수와 셀 간격을 미터로 전달한다. `Advance`의 입력은 초 단위 시간 간격과 셀별 `ShoreContact`다. 수심은 수면 높이에서 바닥 높이를 뺀 값이고 유속은 XZ 방향 m/s다. 거품은 유속으로 이전 위치를 역추적하고 모래의 젖음과 고인 물은 원래 셀에서 감쇠한다. 입력이 잘못되면 기존 상태를 유지한다. `Cells()`의 뷰는 다음 성공적인 갱신이나 재구성 전까지 사용한다.

### 모래의 이동과 파쇄

`BeachSwell`은 주기(초), 파고(미터), 해변 경사를 입력받는다. 해안선을 따르는 좌표와 바다 쪽을 양수로 하는 수직 거리를 `Sample`에 전달하면 수위와 파속, 흰 거품과 물보라 강도를 얻는다. `SampleGrid`는 각 축에서 같은 계산을 공유해 행 우선 순서로 동일한 값을 채운다. 얕아지는 물의 파속과 파봉 비대칭을 이용한 근사 모델이다.

`ShoreContact::breaking`은 0~1의 쇄파 강도다. 격자가 거품 두께와 두께 가중 나이를 유속에 따라 운반한다. `CoastalOptics::foamProfileUV`를 활성화하면 물 정점의 UV에 두께(미터)와 평균 나이(초)를 순서대로 넣는다. 정점 알파는 기존처럼 거품이 없는 비율이다. 시점과 두께에 따라 기포의 위치와 노멀, 물막의 투과율과 반사가 달라진다.

`SandBed::PressAndLift`는 눌린 부피 중 요청한 상한까지를 입자로 분리하고 나머지를 가장자리로 밀어낸다. 돌려받은 ㎥를 `GranularSand::Emit`에 전달한다. 용량이나 입도 때문에 사용하지 않은 양은 즉시 `SandBed::Deposit`으로 돌려준다. 입자가 정착하면 `Collect`에 전달한 함수에서 해당 위치에 부피를 반환한다. 함수가 성공을 반환한 입자만 제거하므로 실패한 입자는 다음 호출에서 다시 처리할 수 있다.

`<LuxEngine/Physics/GranularSand.hpp>`의 `GranularSand`는 독립된 국소 입자 계산기다. `Configure`에 예약할 최대 낱알 수와 난수 시드를 전달한다. `Advance`는 최대 0.1초를 내부에서 1/240초 이하로 나눠 처리한다. 바닥 질의는 월드 XZ에서 높이, 위쪽 법선과 0 이상의 수심을 반환한다. `SandGrain::Part`는 결합된 낱알의 위치, 크기, 식별자를 제공한다. 분리 시 낱알의 식별자와 부피가 유지된다. `Engine_granular_sand`와 `Engine_sand_surface`가 부피 보존, 거품 이동, 오류 복구와 재현성을 검사한다.

`SandGrainLayer`는 정지한 낱알을 지형 삼각형에 정렬한다. `SandPatch`에는 한 꼭짓점의 월드 위치, 두 변의 벡터, 고정 시드와 젖음 비율을 전달한다. 위쪽 법선은 `along.Cross(across)` 방향이다. 한 변의 입자 수는 8~128의 짝수이며, 각 삼각형은 그 제곱의 절반에 해당하는 낱알로 구성된다. 화면상 지름에 따라 입자를 지면에 서서히 묻고, `fullDensity`를 켜면 시야에 들어오는 삼각형에 최대 밀도를 적용한다. `SandLayerStats::grains`는 제출한 낱알 수다. 멀리 있는 모래의 밝기와 재질은 표면 텍스처의 밉맵이 유지한다.

공간 위상의 사인과 코사인은 격자 구성 시 계산한다. 시간 갱신은 각 파형의 시간 위상을 한 번 계산한 뒤 정점에서 재사용한다. 인덱스 버퍼는 파형이 움직여도 유지한다. 같은 시간이나 움직이지 않는 파형에서는 정점을 다시 올리지 않는다. 현재 정점 갱신은 Mesh3D의 GPU 업로드 경로를 사용하므로, 해상도를 높일 때는 CPU 정점 계산과 GPU 동기화 비용을 함께 측정한다.


바다 예제는 주기 수면을 Forge GPU 역 FFT로 생성하고 야코비안으로 파도 마루의 거품을 계산한다. Jolt 부표는 같은 스펙트럼과 시각을 CPU에서 평가해 수면 높이와 유속을 얻는다. [Lakeside Ocean 예제](../samples/LakesideOcean/README.md)

`OceanSpectrumSettings::swells`는 풍파 스펙트럼에 방향, 진폭과 위상이 지정된 너울을 최대 세 개까지 더한다. 패치의 기본 파수에 정수 모드를 곱해 타일 경계에서 연속성을 유지한다. `Renderer3D::BeginScene` 또는 `Renderer3D::Context::BeginScene`에 넘기는 `SceneRenderView::coastalWater`에 `CoastalWaterFrame{timeSeconds, breakerHeight}`를 지정하면 해당 패스에 이중 노멀 샘플링과 해안 거품, 얕은 물의 집광 효과를 적용한다. `timeSeconds`는 0~256초다.

`breakerHeight`는 0~4이며 양수이면 FFT 수면에 해안 쪽으로 이동하는 파봉을 더한다. 버텍스 셰이더가 파도 면과 앞으로 접히는 마루를 변위시키며, `SampleCoastalBreaker`는 같은 식으로 높이와 속도, 포말을 반환한다. X축 음의 방향으로 진행하는 4초 주기의 파도를 월드 원점 주변에 배치한다.

## 해변 쇄파를 가까이서 보기

`CoastalWaterFrame::shoreRunup`이 활성인 해변 경로는 완만하게 깨지는 쇄파를 사용한다. FFT가 만드는 바깥 바다의 잔거품, 파봉에서 깨지는 흰 물, 무너진 뒤 얕은 곳에 펼쳐지는 포말을 별도 신호로 수면에 전달한다. 파면을 덮는 거품의 양과 물속 기포가 만드는 혼탁을 따로 계산한다. 맑은 틈에는 잔물결 법선, 프레넬 반사와 수심에 따른 투과색이 드러난다.

쇄파가 무너질 때 파봉 뒤쪽에도 포말 띠가 남는다. CPU 수면 조회와 GPU 변위가 같은 파봉 위치와 진행 단계로 띠의 폭과 세기를 계산한다. 별도의 유체 이류 시뮬레이션은 아니다. 직선·곡선 해안 모두 파봉과 물막의 거품을 여러 크기로 나누고, 화면에서 구분되지 않는 작은 기포는 평균 피복률로 바꾼다. FFT 백파의 시간 이력과 일반 호수 경로는 이 쇄파 띠와 독립적이다.

전용 수면 반사 누적을 사용할 때는 현재 프레임의 포말 변화 신호도 함께 기록한다. Windows D3D12의 DLSS는 이 신호와 얕은 수심 정보를 사용해 파봉과 물막에서 현재 프레임을 더 반영한다. 가시 수면 반사를 위한 시간 필터도 계속 사용한다.

`SampleLakesideOcean --cinematic --view breakers`에서 해변에 접근하거나 수면 위로 올라가며 세 층을 확인할 수 있다. [카메라 조작](../samples/LakesideOcean/README.md)

## 해무와 잔류 백파

### 연구 자료와 적용 근거

| 자료 | 관찰 또는 기법 | LuxEngine에서 내린 결정 |
| --- | --- | --- |
| [PBRT 4판의 매질 투과율](https://pbr-book.org/4ed/Volume_Scattering/Transmittance) | 광선을 따라 소광 계수를 적분하면 광학 두께를 얻으며, 연속된 구간의 투과율은 서로 곱해진다. | 높이 안개와 국소 안개의 광학 두께를 합친 뒤 구간 투과율을 구한다. |
| [Hillaire, SIGGRAPH 2015 Frostbite 발표](https://advances.realtimerendering.com/s2015/index.html) · [Epic의 국소 안개 문서](https://dev.epicgames.com/documentation/en-us/unreal-engine/local-fog-volumes-in-unreal-engine) | 공통 조명 체계에 입자 밀도를 주입할 수 있고, 국소 매질은 공간에 유한한 경계를 가질 수 있다. | 바람에 움직이는 물보라 일부를 프록셀에 반영한다. LuxEngine은 부드러운 경계의 축 정렬 타원체를 사용한다. |
| [Dupuy와 Bruneton의 실시간 백파 연구](https://liris.cnrs.fr/Documents/Liris-5812.pdf) | 수면의 수평 압축량으로 백파 발생을 찾고, 화면에서 차지하는 면적에 맞춰 피복률을 필터링한다. | 기존 FFT 야코비안 발생식을 유지하고 피복률의 시간 변화를 별도로 계산한다. |
| [Veron 외의 파봉 비말 고속 촬영](https://agupubs.onlinelibrary.wiley.com/doi/10.1029/2012GL052603) | 강풍 수조 실험에서 파봉의 물막이 분열하며 다수의 작은 비말을 만드는 과정을 관측했다. | 장면의 비말 발생 위치는 움직이는 파봉을 따른다. 미세 비말 집단의 광학 효과는 국소 매질로, 눈에 띄는 물방울은 입자로 그린다. 실험의 강풍 조건을 이 장면의 방출률로 환산하지는 않았다. |
| [Callaghan 외의 관측 연구](https://research.universityofgalway.ie/en/publications/observed-variation-in-the-decay-time-of-oceanic-whitecap-foam-6/) · [Crest의 거품 시뮬레이션 설정](https://crest.readthedocs.io/en/4.10/user/ocean-simulation.html#foam) | 552개 개별 쇄파에서 관측한 소멸 시간은 0.2~10.4초로 다양했다. Crest는 생성 강도와 소멸 속도를 독립적으로 조절한다. | LuxEngine은 반감기를 초 단위로 제공한다. 해안 장면의 1.35초는 시각 조정을 위해 선택한 값이다. |

### 공기 중의 안개

기존 프록셀 격자는 64×36×32이며 각 깊이 구간의 중점에서 높이 밀도를 평가했다. 카메라가 안개의 기준 높이를 비스듬히 통과하면 한 구간 안에서도 밀도가 크게 달라질 수 있다. 현재 구현은 기준 높이 아래의 일정한 밀도와 그 위의 지수 밀도를 구간별로 적분한다. 화면 합성은 실제 시선 깊이에서 인접 구간의 투과율을 광학 두께 기준으로 보간한다.

`BeginScene`과 `EndScene` 사이에 `DrawFogVolume(LocalFogVolume{center, radius, density, axisScale, albedo})`으로 뷰당 최대 8개의 국소 안개를 제출할 수 있다. 중심과 반지름은 월드 좌표이며 축별 배율이 최종 반지름을 정한다. 소광 계수는 월드 길이의 역수다. 선형 RGB 산란 알베도는 각 채널 0~1이며 생략하면 씬의 안개색을 사용한다. 타원체 내부에서 밀도는 정규화된 반지름의 제곱에 따라 감소한다. 광선과 타원체가 겹치는 구간만 적분하므로 얇은 구름이 깊이 샘플 중점 사이에 있어도 감쇠에 기여한다. 전역 안개 밀도 0에서도 국소 볼륨만 사용할 수 있다. 잘못된 입력, 씬 밖의 제출, 개수 초과는 `false`를 반환한다.

해안 샘플은 살아 있는 미세 물방울을 해안선 방향의 인접 구간 두 곳에 나누어 집계한다. 입자의 위치·반지름·불투명도로 구름의 중심·폭·소광량을 정하며, 큰 물방울은 근접 입자로 표시한다. 전역 안개와 국소 볼륨은 위상함수와 조명을 공유한다. 매질별 산란 알베도에는 각각의 광학 두께를 가중한다. 조명과 그림자는 구간당 한 번, 국소 밀도가 집중된 위치를 반영해 평가한다. 경계와 빛줄기의 세부 정도는 프록셀 해상도에 제한된다.

검증 예로, 중심 소광 계수가 0.6이고 시선 방향 반지름이 1.5인 타원체를 정중앙으로 통과하면 광학 두께는 `0.6 × 3 × 2/3 = 1.2`다. 산란 알베도가 0이면 투과율은 약 0.301이므로 sRGB 170인 표면은 약 98로 보인다. `Forge_froxel_fog`는 이 값과 볼륨 앞·옆의 표면, 같은 소광량에서 산란색만 바꾼 경우를 GPU 픽셀로 확인한다.

### 물 표면에 남는 거품

`OceanSpectrumSettings::foamHalfLifeSeconds`의 기본값은 0이고 지원 범위는 0~60초다. 양수이면 이전 피복률에 `exp2(-경과시간 / 반감기)`를 곱한 값과 현재 압축으로 생성한 피복률 중 큰 값을 사용한다. 같은 패치 정점이 변위된 물 표면을 따라 이동하며, CPU 수면 조회와 GPU 정점 조립이 같은 규칙을 사용한다. 이전 시각으로 이동하면 현재 파형으로 이력을 다시 시작한다. GPU는 자신이 담당하는 정점의 직전 알파를 읽어 갱신하므로 별도 텍스처나 추가 디스패치가 필요하지 않다.

이 이력은 FFT 백파에 적용된다. 해안 쇄파의 파봉과 앞쪽 포말, 물방울의 재입수로 생기는 거품 패치는 각각 기존 위치·유속·수명 모델을 사용한다. 자유 표면 전체를 따라 흐르는 별도의 유체 이류장과 기포 크기 분포는 구현 범위 밖이다.

### 재현과 확인

Windows D3D12, RTX 5070에서 `Forge_ocean_fft`는 0.375초와 1.750초에 CPU 격자와 GPU 격자로 동일한 장면을 그린다. 반감기 1.35초를 적용한 검증에서 두 시점 모두 20,736픽셀 중 RGB 채널이 3레벨을 초과해 달라진 픽셀은 0개였다. `Engine_ocean_spectrum`은 한 반감기 뒤의 피복률과 되감기 초기화를 수치로 검사한다.

장면에서 효과를 분리해 보려면 다음과 같이 실행한다.

```powershell
.\SampleLakesideOcean.exe --cinematic --view breakers --size 1920x1080 --dlss quality
.\SampleLakesideOcean.exe --cinematic --view aerial --size 576x1024 --rt off --taa off --dlss off --sea-mist off --tick 76 --frames 96 --foam-half-life 0 --sequence instant
.\SampleLakesideOcean.exe --cinematic --view aerial --size 576x1024 --rt off --taa off --dlss off --sea-mist off --tick 76 --frames 96 --foam-half-life 1.35 --sequence retained
```

두 항공 시퀀스의 첫 프레임은 픽셀 단위로 일치했다. 프레임 60에서는 전체 픽셀 중 12.57%에서 RGB 채널 하나 이상이 3레벨을 초과해 달라졌다. 이 비율은 동일한 카메라·시간·조명에서 잔류 거품 때문에 변한 출력 픽셀의 비율이다.

## 곡선 해안과 모래

`CoastalWaterFrame::arc`가 비어 있으면 기존 직선 해안이 유지된다. `CoastalArc`의 중심은 월드 XZ 좌표이며 반길이, 양 끝의 X 방향 변위, 주기를 지정한다. +X 쪽이 바다다. 곡선 사용 시 `shoreRunup`은 양수여야 한다. 입력 시간은 초 단위이며 64주기에서 순환한다. `ShoreX`는 해당 Z의 기준 해안선, `Sample`은 쇄파 변위·기울기·속도·포말, `CrestX`는 포말이 생기는 파봉의 매개변수 X를 계산한다. 수면을 조회할 때 FFT 성분과 위 변위를 함께 고려한다. 젖음이 필요한 불투명 재질은 `wettingResponse`를 설정한다. `Wetness`는 젖은 막의 위상 기반 근삿값을 반환한다.

곡선 해안에서는 밀려온 물이 도달한 거리와 파도의 위상으로 되돌아가는 물의 변위와 잔포말을 근사한다. `Sample`과 GPU의 수면 정점·모션 벡터는 같은 식을 사용한다. `Wetness`는 물이 빠지는 동안 젖음을 유지하고 해안선 안쪽 8~9m에서 부드럽게 0으로 줄어든다. 되돌아가는 잔포말만으로는 `CrestX`가 새 파봉을 만들지 않는다. 이 효과는 지형의 물길이나 유량을 푸는 유체 시뮬레이션이 아니다.

`Mesh3D::ShareOceanGrid`는 동일한 GPU 장치의 FFT 정점 버퍼를 참조하고 새 인덱스만 만든다. 간격은 2 이상이면서 격자 해상도를 나누는 2의 거듭제곱이어야 한다. 각 변의 모든 정점을 유지하기 때문에 서로 다른 해상도 사이에 틈이 생기지 않는다. 대표 격자에서 한 번만 `UpdateOcean`을 호출한다. 새로운 격자를 만들지 못하면 원래 메시가 유지된다.

`BuildSandSurface`는 색상, 법선, 거칠기용 반복 RGBA8 맵을 생성한다. 입력을 거부하면 기존 결과를 보존한다. `MaterialTextures3D`의 `detailColor`, `detailNormal`, `detailRoughness`에 직접 연결하려면 `Material3D::surface`를 지정하고 같은 장치에서 텍스처를 준비한다. 색상은 sRGB, 법선은 NormalVariance, 거칠기는 PerceptualRoughness로 밉을 생성한다. 입자층과 기본 텍스처의 실제 폭 비율을 `detailScale`에 사용한다.

[해운대 샘플](../samples/Haeundae/README.md)에 지형과 쇄파, 부력, 카메라, 반복 가능한 측정 예가 있다.
