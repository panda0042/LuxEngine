# 지속적 통합

`main`으로 향하는 PR, `main` 푸시, 수동 실행에서 검증한다. 작업 브랜치 푸시와 PR 이벤트로 같은 빌드를 중복 실행하지 않는다. 같은 PR에 새 커밋을 올리면 이전 실행을 취소한다.

## 검증 구성

| 워크플로 | 실행 단위 | 검사 |
| --- | --- | --- |
| LuxEngine CI | Windows / MSVC 2022 | Debug·Release 전체 빌드, 공개 헤더 독립 컴파일, headless 회귀, 씬 퍼징, SDK·에디터·플레이어 배포 |
| Linux and macOS CI | Linux·macOS 각각 Debug·Release | 엔진·에디터·샘플·도구·공개 헤더 빌드, headless 회귀, 설치 SDK로 MinimalGame 빌드·실행 |
| Linux and macOS CI | Linux ASan·UBSan | 엔진의 메모리·정의되지 않은 동작 검사, 씬·계층·물리·리소스·런타임 파싱 회귀, 씬 변이 입력 10,000회 |
| Code Quality | C++ 형식 | PR 또는 푸시에서 변경한 자체 소스에 clang-format 21.1.8 적용 여부, 패치 공백 검사 |
| Code Quality | 워크플로 | actionlint 1.7.11로 Actions 표현식·잡·셸 문법 검사 |
| Code Quality | Vulkan 셰이더 | 전체 Linux 빌드와 별도로 glslang으로 자체 Forge 셰이더를 컴파일해 GLSL 오류를 먼저 보고 |
| Code Quality | Windows·Linux·macOS | .NET 네이티브 호스트 팩 탐색의 CMake 회귀 |
| Code Quality | C# | .NET 10 ScriptCore와 이를 참조하는 게임 스크립트 빌드, 경고를 오류로 처리 |
| Code Quality | Windows 배포 계약 | 잘못된 구성·Debug CRT 거부, 재배치 중 사용자 데이터 보존, Forge·C# 배포 파일 누락 거부, PowerShell 종료 코드 전파 |

기본 CI는 14개 잡으로 구성했다. headless 테스트는 화면과 GPU가 필요 없는 테스트이며 `long`·`slow` 라벨은 제외한다. 실제 GPU 렌더링 검증은 이 구성에 포함하지 않는다. 호스팅 러너의 가상 디스플레이를 실제 GPU 검증 결과로 취급하지 않는다.

## 의존성과 재현성

The Forge는 `cmake/TheForge.cmake`에 기록한 리비전의 `Common_3`를 별도 체크아웃한다. .NET 10 SDK와 Python 3.12도 명시적으로 준비한다. Windows는 Qt 6.8.3, vcpkg 의존성, Jolt Physics 5.6.0을 설치한다. 이전 Vulkan SDK·별도 DXC 설치는 Windows D3D12 빌드에서 제거했다.

Unix의 SDL3·Jolt·stb는 `tools/ci/SetupUnixDependencies.sh`의 고정 리비전에서 미리 빌드·설치하고 캐시한다. 시스템 라이브러리는 apt 또는 Homebrew로 설치한다. Jolt의 Debug·Release 아카이브를 각각 설치한다. CI의 준비 단계에서만 내려받으며 프로젝트의 CMake 구성은 다운로드를 수행하지 않는다.

`LUX_ENABLE_SANITIZERS=ON`은 Linux GCC·Clang의 엔진 타깃을 계측한다. The Forge 외부 소스와 .NET CLR은 이 검사 대상에서 제외했다. 일반 빌드에서는 기본값 `OFF`를 유지한다.

## 실패 진단

바다 샘플의 이전 버전에 `--showcase` 옵션이나 업로드 대기 시간 지표가 없으면 `python tools/CompareFrameStability.py 이전실행파일 새실행파일 결과폴더 --cinematic`을 사용한다. 두 버전 모두 같은 시네마틱 장면에서 프레임률과 화면 표시 간격 p95·p99를 측정한다.

두 Windows Release 실행 파일의 프레임 안정성을 비교하려면 `python tools/CompareFrameStability.py 이전실행파일 새실행파일 결과폴더`를 실행한다. 바다 검증 경로는 1280×720에서 DLSS와 레이 트레이싱을 끄고 전후 실행 순서를 바꿔 가며 측정한다. `--max-p99-regression`은 허용한 p99 악화율을 넘으면 실패로 반환한다. 같은 GPU에서 다른 앱의 부하는 최소화한다.

테스트와 구성 로그, JUnit 결과를 성공·실패와 관계없이 아티팩트로 보관한다. Windows는 SDK·에디터·플레이어 ZIP도 검증 후 보관한다. 의존성 구성이나 빌드가 실패하면 뒤 단계를 성공으로 처리하지 않는다. 테스트가 하나도 등록되지 않은 경우에도 실패한다.

Windows 배포에는 `LuxForge.dll`, `DIRECT3D12/`, `gpu.data`, `gpu.cfg`, Forge의 벤더·컴파일러 DLL, `managed/`, `nethost.dll`이 필요하다. 필수 파일을 검증한 다음 SDK 재배치 및 독립 실행 환경을 검사한다.

샘플을 포함한 빌드는 `LuxSampleContent.txt`에 렌더 레이어가 사용하는 배포 파일을 기록한다. SDK 설치와 Windows 에디터·플레이어 패키지는 `bin` 또는 실행 파일 옆에 같은 상대 경로로 파일을 둔다. 성륜의 호수는 `scenes/AstralMere.lux`로 연다. Windows 패키징은 파일이 누락되거나 비어 있으면 기존 패키지를 교체하기 전에 중단한다. `Samples_installed_layer_content`는 별도 폴더에 설치해서 파일 목록과 빌드 결과의 바이트가 일치하는지 검사한다.

Windows CI는 MSVC 개발자 셸에서 `VerifySdkRelocation.ps1 -CheckNinja`로 재배치한 SDK의 간접 헤더 추적도 검사한다. 초기 컴파일러 탐지에서 잘못된 접두사를 받은 상황을 만들고, 헤더만 바꿔 실행값이 10에서 20으로 바뀌는지 확인한다. 무변경 재빌드는 실행 파일을 다시 연결하면 안 된다. 같은 출력 폴더를 쓰는 소비자 6개를 병렬로 빌드하고, 출력 경로가 기존 파일로 막힌 경우의 보존과 재시도도 확인한다. 셰이더·관리 어셈블리·모델·라이선스 파일을 일부 지운 뒤에는 실행 파일을 다시 링크하지 않고 원본과 같은 바이트로 복구해야 한다.

Windows SDK에 `LuxEditor.exe`가 포함된 경우 `VerifySdkRelocation.ps1`은 재배치한 `bin`에서 개발 도구 경로를 제외하고 에디터 버전·도움말·초기화도 검사한다. Qt와 libzip의 전이 DLL이 빠지면 게임 소비자가 정상이어도 이 검사에서 실패한다. 에디터를 빌드하지 않은 SDK에는 이 검사를 적용하지 않는다.

로컬에서 CI 자체를 검사하려면 다음 명령을 사용한다.

```sh
actionlint
python3 -m unittest discover -s tools/ci/tests -v
python3 tools/ci/CheckFormatting.py --base origin/main
python3 tools/ci/CheckShaders.py --platform VULKAN
cmake -DTEST_ROOT=/tmp/lux-host-fixture -P cmake/tests/DotnetHostTest.cmake
```

`CheckShaders.py`는 호스트 빌드가 쓰지 않는 백엔드의 셰이더도 컴파일한다. Windows에서는 Vulkan SDK의 `glslangValidator`(`VULKAN_SDK` 또는 `FSL_COMPILER_VK`)로 `--platform VULKAN`, 동봉 DXC로 `--platform DIRECT3D12`를 검사할 수 있다. Metal(`MACOS`)은 macOS의 `xcrun metal`이 필요해 macOS 빌드에서만 검사한다. 컴파일러가 없으면 생략하지 않고 실패한다.

PowerShell 배포 회귀는 `tools/Tests/TestPackagingIntegrity.ps1`, `TestSdkRelocationSafety.ps1`, `TestWindowsRuntimePackaging.ps1`에서 실행한다. `TestPowerShellTestExitCodes.ps1`은 GitHub의 실제 `pwsh` 종료 규칙으로 성공과 실패가 올바르게 전달되는지 검사한다.

## 배포 입력과 전용 GPU 검증

전용 GPU 빌드에는 샘플을 포함한다. Frontier County, 설산, 바다, 해운대와 에디터·플레이어 실행을 검사하고, 같은 HDR을 요청한 뷰들의 전처리 공유, 그림자 전환, 중단된 씬과 빈 씬의 정점 버퍼 해제를 확인한다. `Engine_longrun`은 이 워크플로에서 60초간 실행한다. Windows 작업 세트와 Linux RSS는 KiB 단위다. GPU 할당량은 엔진이 추적하는 리소스 크기이며 드라이버 전체 메모리 사용량과 다르다.

`python tools/ci/CheckDelivery.py`는 Git 인덱스에 없는 신규 빌드 소스와 정적인 CMake 파일 참조 누락을 알린다. 로컬에서 새 파일이 아직 추적되지 않으면 실패하며 인덱스는 수정하지 않는다. Forge가 Git 체크아웃이면 구성 단계에서 고정 리비전과 HEAD를 대조한다. Git 정보가 없는 소스 배포본은 Config.h 내용과 치환 조건을 검사한다.

`.github/workflows/gpu.yml`은 기본 브랜치의 수동 실행과 매주 월요일 03시 17분 한국 시간에 실행하도록 정의했다. 저장소 변수 `LUX_GPU_CI=enabled`와 `lux-gpu` 라벨의 Windows x64 자체 호스팅 러너가 있어야 한다. 대화형 데스크톱, D3D12 드라이버, Visual Studio, CMake, Python, .NET, Qt 및 엔진 의존성이 준비된 전용 머신을 사용한다. PR에서 이 러너를 실행하지 않는다. 필수 테스트가 누락되거나 생략되면 실패하며 결과 XML과 어댑터 정보를 보관한다.

`python tools/ci/CheckDelivery.py --gpu-regex`로 같은 테스트 목록을 확인한다. 전용 GPU 검사에는 `Forge_scene_descriptors`, `Forge_taa_quality`, `Forge_postfx`, `Forge_nvidia_dlss`, `Forge_ray_traced_lighting`, `Forge_virtual_shadow_map`도 포함한다. 하드웨어 지원 여부는 각 실행의 장치 정보와 분기 결과로 확인한다. 필수 검사에는 GPU 시야 선별, 광선 추적 속성 압축 진단, 물체 움직임 벡터, 에디터에서 저장한 씬의 플레이어 실행이 포함된다. `ctest --output-junit gpu.xml`로 만든 결과는 `python tools/ci/CheckDelivery.py --gpu-report gpu.xml`로 검증한다.
