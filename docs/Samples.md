# 엔진 샘플

다섯 개의 독립 실행 샘플은 `samples/Common`과 `samples/Assets`를 공유한다. Visual Studio의 기본 시작 프로젝트는 `SampleAsterRidge`다.

| 경로 | 빌드 타깃 | 확인할 기능 |
| --- | --- | --- |
| `samples/AsterRidge/` | `SampleAsterRidge` | 고산 지형·숲, 체적 안개, 관측소, 자유 비행과 자동 카메라 |
| `samples/Haeundae/` | `SampleHaeundae` | 해운대 해변, 도시 지형, 쇄파와 부력 |
| `samples/TidalCove/` | `SampleTidalCove` | 젖은 모래, 낱알 파쇄와 퇴적, 해안 거품, 암초의 쇄파, 낮과 노을, 수중 굴절 |
| `samples/LakesideOcean/` | `SampleLakesideOcean` | 노스라이트 곶, FFT 수면, 등대, 부력과 동적 기상 |
| `samples/CargoYard/` | `SampleCargoYard` | 화물 구역 스트리밍, 동적 상자, 3D 캐릭터 이동과 검수 |
| `samples/FrontierCounty/` | `SampleFrontierCounty` | 호숫가 월드와 렌더링 디버그 패널. `--smoke-test`로 패널 닫기, 이동, 다시 열기를 24프레임 동안 검사 |

## 빌드와 실행

[성륜의 호수](../scenes/AstralMere/README.md)는 아스테르 능선의 지형을 사용하는 별도 SDK 데모다. 샘플을 포함해 빌드한 LuxEditor와 LuxPlayer에서는 `scenes/AstralMere/AstralMere.lux`로 같은 유적의 카메라와 조명을 확인한다. 독립 실행본에서 공명과 자동 비행을 조작할 수 있다.

엔진이 요구하는 개발 패키지와 셰이더 컴파일러를 먼저 설치한다. CMake는 네트워크에서 샘플 에셋이나 라이브러리를 다운로드하지 않는다.

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Debug -DLUX_BUILD_TESTS=ON
cmake --build build --target SampleAsterRidge
./build/bin/SampleAsterRidge --winter
```

Visual Studio 같은 다중 구성 생성기는 `cmake --build build --config Debug --target SampleAsterRidge`로 빌드하고 `build/bin/Debug/`의 실행 파일을 연다. 실행 파일 옆의 `assets/`와 `shaders/`를 함께 유지한다.

## 노스라이트 곶

`SampleLakesideOcean`은 새로 생성한 현무암 해안의 파도 가까이에서 시작한다. `--view beacon`은 등대를 선회하고 `--weather squall`은 비구름과 강풍을 적용한다. 마우스 오른쪽 버튼으로 시점을 돌리며 WASD로 이동한다. Q/E는 고도 조절, V는 시점 변경, N은 파도 소리 전환이다. [바다 샘플 안내서](../samples/LakesideOcean/README.md)에서 촬영과 그래픽 설정을 확인할 수 있다.

## 부산 해운대

`SampleHaeundae --size 1920x1080 --uncapped`로 연다. 1~9로 시점을 바꾸고 5로 조개껍데기와 모래 입자, 9로 물이 빠진 자리를 본다. F는 해변 상공에서 수면으로 내려오는 자동 비행, G는 한낮·노을·구름 전환, M은 파도 소리다. [재현 방법과 참고 자료](../samples/Haeundae/README.md)에 세부 설정과 적용 범위를 정리했다.

`SampleTidalCove --sand`로 돌이 모래에 닿는 순간을 확대한다. 4는 해안 거품, 5는 돌 충돌, 6은 한 덩어리에서 갈라지는 여덟 낱알을 보여준다. `--reef`로 암초를 열고 T 키로 낮과 노을을 전환한다. [Tidal Cove 안내서](../samples/TidalCove/README.md)에 촬영 방법과 물리 모델의 범위를 정리했다.

## Frontier County

`SampleFrontierCounty`로 호숫가에서 시작한다. Tab으로 디버그 패널을 열거나 닫고, 패널을 닫은 상태에서 WASD로 이동한다. P는 일시정지, F3는 통계 표시다.

## Cargo Yard

화물 기지는 WASD 또는 방향키로 세 검수 지점을 이동한다. 노란 바닥 표지에서 E를 누르면 검수를 완료한다. Space는 점프이며, 오른쪽 패널은 활성 구역, 최근 로드·해제, 동기 적용 시간을 표시한다. 샘플은 내장 도형으로 임시 구역 파일을 생성하며 DLSS를 끈다. `SampleCargoYard --tour`는 입고·보관·출고 구역을 검수하고 입고 구역으로 돌아오는 자동 시연이다. `--sequence 폴더`는 같은 경로를 실행하고 빈 폴더에 30 FPS 영상용 PPM 프레임을 저장한다.

## Aster Ridge

아스테르 능선 관측소는 WASD로 비행하고 Q/E로 고도를, IJKL로 시점을 조정한다. F는 자동 비행, R은 시작 지점, Esc는 종료다. `--flythrough`로 자동 비행부터 시작할 수 있고 `--capture 파일.ppm` 또는 `--sequence 빈폴더`로 엔진 출력을 저장할 수 있다. 지형·수목·시설은 코드에서 생성한다. 암벽에 [CC0 Rock 3 재질](../samples/Assets/TropicalRock/source-manifest.json), 하늘에 [CC0 Wasteland Clouds HDRI](../samples/Assets/LakesideOcean/cinematic-sky.json)를 사용한다.

첫눈 내린 호숫가 산장을 보려면 다음 명령으로 실행한다. `--winter`는 1920×1080과 균형 간접광을 기본으로 사용한다. `--gi off`와 `--gi on`으로 간접광을 끄거나 기존 두 광선 방식으로 바꾼다. F를 누르면 12초 동안 설산에서 산장 앞 울타리까지 비행한다. R은 산장 앞으로 돌아간다.

```sh
SampleAsterRidge --winter --size 1920x1080 --aa quality --gi balanced --reflections
```

최고 FPS 설정으로 산장 자유 비행을 시작하려면 아래 명령을 사용한다. 이 설정은 앱의 수직 동기화와 레이 추적, 그림자, GTAO, 체적 안개, 구름, 블룸, 국부 노출을 끈다. DLSS를 사용할 수 없으면 TAA로 처리한다. 실행 중 F1은 최고 FPS, F2는 일반 그림자·안개와 DLSS Quality, F3은 처음 요청한 장면 효과를 사용한다. 최고 FPS로 시작한 경우 F3에서 업스케일링은 Quality로 돌아간다. 수직 동기화는 실행 중에 계속 꺼져 있다.

```sh
SampleAsterRidge --winter --size 1920x1080 --max-fps --aa ultra --gi balanced --reflections
```

숫자 1~4로 산장, 빙산, 상공, 현관 위치를 선택한다. 마우스 오른쪽 버튼을 누른 상태로 시점을 움직인다. Shift는 가속, Ctrl은 정밀 이동, C는 누르고 있는 동안 확대다. 이 모드는 자유 관찰용으로 건물과 나무의 충돌을 제한하지 않는다.

빙하호 자유 비행의 카메라 높이는 지형 함수와 가까운 타일의 실제 삼각형 높이, 호수 기준 높이 중 가장 높은 곳을 따른다. 겨울 산장에서는 부지 평탄화와 눈밭 높이도 반영한다. 현관과 창틀, 손잡이, 경첩은 실제 메시이며 창의 발광은 밝기 지도로 조절한다. 목재의 결 방향은 각 면의 긴 변을 따라 배치한다. 지붕 눈은 가장자리의 높이를 유지하면서 안쪽에 굴곡을 준다.

호숫가 가문비나무는 [식생 메시 준비](Materials.md#식생-메시-준비)로 중복 정점을 정리하고, 수목별 위치·회전·크기를 지정해 [GPU 인스턴싱](Materials.md#gpu-인스턴싱)으로 원본 메시를 공유한다. 겨울에는 잎과 작은 가지에 각각 0.03, 0.05의 처짐을 적용하고 [눈 덮임](Materials.md#잎과-작은-가지에-쌓인-눈)은 0.72, 0.58로 지정한다. 줄기에는 처짐과 눈을 적용하지 않는다.

나무의 투영 크기가 800픽셀 부근이면 입체 솔잎을 추가하거나 제거하고 90픽셀 부근이면 단순한 잎 메시와 전환한다. 줄기와 가지는 두 전환에서 유지된다. 벤치마크 마지막 줄에 인스턴스 명령 수(`batches`), 패스별 제출 인스턴스 합계(`instances`), 원거리 나무 수(`farTrees`), 근거리 솔잎이 적용된 나무 수(`detailTrees`)가 표시된다.

`--gpu-culling`으로 가문비나무의 [GPU 가시성 판정](TheForge.md#인스턴스-가시성-및-간접-그리기)을 켠다. 기본값은 CPU 판정이다. 빙하호와 산장에서는 실행 중 F4로 CPU와 GPU 선별을 전환한다. 창 제목에 실제 선별 경로를 표시한다. GPU 선별을 요청했지만 간접 명령이 없으면 `CPU 선별 (GPU 요청)`으로 표시한다. `간접`은 현재 프레임의 간접 그리기 수이고 `가시`는 완료된 프레임 슬롯의 가시 인스턴스 수와 후보 수다. 벤치마크의 `indirect`는 마지막 프레임의 간접 그리기 수다. `completedVisible`은 이전에 완료한 슬롯의 가시 인스턴스 수와 후보 수다. 나무 한 그루가 줄기, 가지, 잎 등 여러 메시로 나뉘므로 나무 수와 다르다.

```powershell
.\SampleAsterRidge.exe --winter --size 1920x1080 --benchmark --uncapped --aa quality --gi balanced --reflections --gpu-culling
```

`--fast`는 균형 설정, `--uncapped`는 수직 동기화만 해제한다. `--benchmark`는 준비 후 60프레임을 제외하고 360번의 화면 제출 간격을 기록한다. 평균 FPS는 표본 수를 경과 시간으로 나눈 값이며 `low1`은 가장 느린 네 프레임의 평균 시간으로 계산한다. 물리 시간과 카메라는 프레임 번호를 기준으로 진행한다. 일반 자유 비행의 창 제목은 실시간 제출 속도를 보여 준다.

빙하호와 산장은 615×615 지형 정점을 49개 타일로 나눈다. CPU가 카메라와 타일 사이 수평 거리와 타일별 높이 오차에 따라 두 인덱스 해상도 중 하나를 고른다. 정밀 타일의 정점 셰이더는 전환 거리의 74%부터 원거리 높이로 보간한다. 타일 외곽은 원래 정점을 유지한다. `Terrain triangles`는 가시성 판정 전 선택한 지형 삼각형 합계다. 산장의 근접 적설 메시와 구조물은 별도다.

빙하호의 근접 자유 비행은 `SampleAsterRidge --ice-detail`로 실행한다. 창 크기는 기본 1920×1080이다. 원경에서 시작하는 `--sunrise`는 기본 2560×1440이며, 둘 다 `--size 1920x1080`으로 변경할 수 있다. F를 누르면 설산 전경에서 빙벽 앞으로 내려온 뒤 수면 가까이에서 자유 비행으로 돌아간다. R은 시작 위치 복귀, P는 후처리 비교다. `--baseline-post`는 기본 블룸과 톤 매핑을 적용한 비교 화면으로 시작한다.

지원 GPU에서는 방향광 레이 그림자와 수면 반사·굴절을 켠다. H로 방향광 레이 그림자를 전환한다. G로 레이 간접 확산광을 켜고 끌 수 있으며, 기본값은 `--gi off`다. 기본 레이 간접광은 `--gi on`, 필터를 사용하는 간접광은 `--gi balanced`로 비교한다. `--reflections`는 일반 표면의 반사도 추적한다. DLSS 지원 환경에서 1080p 이하의 기본 모드는 네이티브 DLAA, 그 이상은 DLSS Quality다. T로 DLAA, DLSS Quality, TAA를 차례로 전환한다. `--aa dlaa`, `--aa quality`, `--aa performance`, `--aa ultra`, `--aa taa` 또는 기존 `--taa`로도 선택할 수 있다. 미지원 장치에서는 TAA를 사용한다. `--capture 파일.ppm`은 고정된 카메라와 시간으로 이미지와 GPU 시간 통계를 기록한다.

빙하호에서 1080p로 DLSS Quality, 간접광 필터, 불투명 표면 반사를 함께 요청하는 명령은 다음과 같다.

```sh
SampleAsterRidge --ice-detail --size 1920x1080 --aa quality --gi balanced --reflections
```

D3D12의 균형 모드는 2×2 픽셀 공간 필터를 사용하며 TAA 또는 DLSS가 동작하면 불투명 표면의 간접광을 별도로 누적한다. 벤치마크의 `giHistory`와 `depthReuse`는 마지막 프레임의 간접광 이력 및 화면 깊이 재사용 패스 수다. 레이 쿼리를 지원하지 않으면 기본 환경 조명을 유지한다. 캡처 로그에는 실제 DLSS 내부 크기, 필터·수면 이력 패스와 단계별 GPU 시간 중앙값이 표시된다. 수면 앞 유빙 4개는 Jolt 강체로 시뮬레이션한다. 물높이와 유속에서 구형 부력과 항력 충격량을 근사하고 약한 수평 복원력을 적용한다. 고정 시점 캡처는 같은 시간의 물리 스텝을 중복 적용하지 않는다.

하늘은 동적 대기로 그리며 수면의 환경 반사에 [CC0 Lakeside Sunrise HDRI](../samples/Assets/LakesideSunrise/source-manifest.json)를 사용한다. 호숫가는 [CC0 Norway Spruce](../samples/Assets/FrontierVegetation/source-manifest.json)를 재사용한다. 눈과 빙하 얼음의 색·노멀·거칠기 맵은 [BakeSnow.py](../samples/AsterRidge/BakeSnow.py)로 재생성할 수 있다.

## 공통 진입점

`main`을 직접 작성하는 대신 진입점이 있는 `.cpp` 한 곳에서만 헤더와 매크로를 사용한다.

```cpp
#include <LuxEngine/EntryPoint.hpp>

int RunGame(int argc, char** argv) {
    // 옵션 처리, Application 생성, Initialize()와 Run()을 호출한다.
    return 0;
}

LUX_ENGINE_MAIN(RunGame)
```

콜백은 `int(int, char**)` 형식이다. 명령행 인자와 반환 코드를 그대로 전달하고, 처리되지 않은 예외는 오류 로그와 종료 코드 1로 바꾼다. SDL의 플랫폼 진입점 코드가 중복 생성되지 않도록 `EntryPoint.hpp`를 공용 헤더나 여러 `.cpp`에 포함하지 않는다. 설치한 SDK의 MinimalGame과 에디터가 생성하는 게임 템플릿도 같은 진입점을 사용한다.

## 회귀 테스트와 에셋

`ctest --test-dir build -L sample --output-on-failure`로 검사한다. GPU 검사는 그래픽 장치와 표시 세션이 필요하다. `SampleFrontierCounty_font_source`는 ImGui 내장 폰트의 원본과 빌드 입력을 비교한다.

`samples/Assets/rainy-creek`는 Frontier County가 사용하는 바위와 식생 원본 묶음이다. `python tools/PrepareRainyCreekAssets.py --verify`로 기록된 파일 해시과 대조한다. 파도 소리는 `samples/Assets/LakesideOcean/surf.wav`에 있다.

한글 폰트는 Kenney 패키지와 구분해 `samples/Assets/DungGeunMo/`에 보존했다. 폰트 자체의 퍼블릭 도메인 선언과 공식 배포 페이지의 사용권, 원본 TTF와 압축 파일의 해시를 기록했다. 이 폰트의 사용권을 CC0로 바꿔 표기하지 않는다.

출처 목록은 `samples/Assets/LICENSES.txt`, 전체 패키지 목록은 `samples/Assets/assets.lock.json`에 있다. `Samples_cc0_assets` 테스트는 위 CC0 패키지와 명시된 퍼블릭 도메인 폰트의 사용권·파일 해시를 검사한다. 원본 에셋에 줄바꿈 변환이 적용되지 않도록 `.gitattributes`에도 지정했다.
