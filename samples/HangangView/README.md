# 한강의 푸른 저녁

반포 한강공원의 야경에서 영감을 얻은 실시간 3D 전망입니다. 강변 산책로, 교량, 도심의 불빛, 전망대, 여객선이 한강 수면에 비칩니다. 창문과 교량 조명은 발광 재질을 쓰고, 산책로와 도로는 알베도·노멀·거칠기 맵을 씁니다. 빌드할 때 절차적으로 생성한 HDR 하늘을 배경, 환경광, 수면 반사에 사용합니다.

하드웨어 레이 쿼리를 지원하는 GPU에서는 수면의 반사와 굴절, 방향광과 가까운 가로등 두 개의 그림자에 레이 트레이싱을 사용합니다. 건물과 산책로의 반사는 기본적으로 HDR 이미지 기반 조명을 사용하며 `--reflection-rt-on`으로 불투명 표면의 레이 반사를 켤 수 있습니다. 기본 수면 반사는 프레임마다 한 방향을 샘플링하고, 수면 깊이·법선과 반사 가상점 깊이가 일치하는 이전 반사를 누적합니다. 시간 필터를 끄면 거칠기와 입사각에 따라 한 방향 또는 대칭인 두 방향을 샘플링하는 공간 필터를 사용합니다. 레이 트레이싱을 끄면 수면 반사는 전용 HDR 큐브맵을 샘플링합니다. 수면은 같은 FFT 파도를 6×2 타일에서 재사용하며, FFT를 사용할 수 없으면 고정 잔물결 메시로 표시합니다. 기본 설정에는 TAA, 가상 그림자, HDR 톤 매핑, 다중 해상도 블룸, 거리 안개가 들어 있습니다.

## 실행과 조작

배포 폴더에서 `SampleHangangView.exe`를 실행합니다. 기본 창 크기는 1760×990이며 `--size WIDTHxHEIGHT`로 조정할 수 있습니다. Windows에서 `--display2`를 주면 `DISPLAY2`에 배치합니다. `--fullscreen`은 선택한 모니터의 기본 해상도로 전체 화면을 표시합니다.

| 입력 | 동작 |
| --- | --- |
| `WASD` | 산책로에서 이동 |
| 마우스 오른쪽 버튼을 누르고 드래그 | 시점 회전 |
| `Home` | 시작 시점 |
| `Space` | 수면과 여객선 일시정지 |
| `R` | 레이 트레이싱 전환 |
| `T` | TAA와 화면 공간 안티에일리어싱 사이 전환 |
| `B` | 블룸 전환 |
| `F` | 수면 반사 공간 필터 전환. `Y`로 시간 필터를 껐을 때 적용 |
| `Y` | 수면 반사 전용 시간 필터 전환 |
| `L` | 가로등 그림자 전환 |
| `Esc` | 종료 |

샘플을 활성화한 엔진 CMake 구성에서 `SampleHangangView` 타깃을 빌드합니다. 현재 소스로 설치한 LuxEngine SDK를 이용한 독립 구성도 지원합니다. 빌드에는 HDR 환경맵을 생성할 Python 3.8 이상이 필요합니다. 독립 빌드는 인접한 `samples/Assets` 폴더에서 지면 재질을 복사합니다.

```powershell
.\SampleHangangView.exe --display2 --fullscreen
.\SampleHangangView.exe --display2 --fullscreen --capture hangang.ppm
.\SampleHangangView.exe --size 1920x1080 --capture hangang-full-ray.ppm --reflection-rt-on
.\SampleHangangView.exe --display2 --capture hangang-raster.ppm --rt-off
.\SampleHangangView.exe --display2 --capture hangang-effects-off.ppm --taa-off --post-off
.\SampleHangangView.exe --size 1920x1080 --benchmark-frames 360 --benchmark-fast-pan
.\SampleHangangView.exe --size 1920x1080 --benchmark-frames 360 --benchmark-fast-pan --water-temporal-off
.\SampleHangangView.exe --size 1920x1080 --capture-sequence reflection-on --sequence-frames 120
.\SampleHangangView.exe --size 1920x1080 --capture-sequence reflection-off --sequence-frames 120 --water-temporal-off
.\SampleHangangView.exe --size 1920x1080 --capture-sequence reflection-frozen --sequence-frames 80 --sequence-freeze-scene
.\SampleHangangView.exe --size 1920x1080 --benchmark-frames 360 --benchmark-pan --reflection-rt-off --refraction-rt-off --sun-rt-off --local-shadow-off
.\SampleHangangView.exe --smoke-test
```

단일 캡처는 시간과 카메라를 고정하고 HDR 환경맵, 수면 반사, 활성화된 렌더링 패스가 준비된 뒤 PPM으로 저장합니다. `--smoke-test`는 장면이 준비됐는지 확인하고 종료합니다. 콘솔에는 GPU FFT, 레이 트레이싱 패스, TAA 리졸브와 히스토리 패스, 블룸 설정, GPU 프레임 시간이 기록됩니다.

`--water-rt-off`, `--reflection-rt-off`, `--refraction-rt-off`, `--sun-rt-off`는 각각 수면 반사, 불투명 표면 반사, 수면 굴절, 방향광의 레이 트레이싱을 끕니다. `--local-shadow-off`는 가까운 가로등 두 개의 레이 트레이싱 그림자를 끄고, `--water-filter-off`는 수면 반사 공간 필터를 끕니다. `--water-temporal-off`는 수면 반사 전용 시간 필터를 끕니다. `--rt-off`와 `R` 키는 전체 레이 트레이싱 상태를 전환합니다. `R`로 다시 켜면 개별 비활성화 옵션이 적용됩니다.

`--benchmark-frames N`은 리소스 준비 뒤 60프레임을 예열하고, 여객선과 파도를 매 프레임 고정 시간 간격으로 움직이면서 GPU 타임스탬프를 수집합니다. `--benchmark-pan`은 완만한 좌우 회전을, `--benchmark-fast-pan`은 초당 최고 약 134도의 빠른 회전과 정지를 반복합니다. `HANGANG_BENCHMARK` 행의 `gpu_samples`, `gpu_p50_ms`, `gpu_p95_ms`를 비교합니다. `water_temporal_resolve_passes`와 `water_temporal_history_passes`는 수면 반사 필터와 이전 프레임의 이력이 실제 적용됐는지 보여줍니다. 프레임 ID로 중복과 준비 표본을 제외하며, 측정 구간의 GPU 타임스탬프가 누락되면 실패로 처리합니다. 벤치마크는 캡처 및 스모크 테스트와 별도로 실행합니다.

`--capture-sequence DIR`은 비어 있는 폴더에 `frame-0000.ppm`부터 기본 120장의 연속 화면을 저장합니다. 프레임 번호, 시뮬레이션 시간, 카메라 각도와 수직 시야각은 `HANGANG_SEQUENCE_FRAME` 행에 기록합니다. `--sequence-frames N`으로 1~360장을 선택할 수 있습니다. 빠른 회전 경로는 120프레임마다 반복합니다. 첫 20프레임 동안 카메라는 정지하고, 20번부터 오른쪽으로 회전해 40번에 멈춥니다. 80번부터 왼쪽으로 회전해 100번에 다시 멈춥니다. `--sequence-freeze-scene`을 사용하면 파도와 배가 고정되므로, 회전이 끝난 직후의 40~43번 프레임을 충분히 기다린 72~79번 프레임과 같은 위치에서 비교할 수 있습니다.

외관 참고 자료는 [Visit Seoul 반포대교 야경](https://english.visitseoul.net/etc/Banpodaegyo-Bridge-at-Night_/16406)입니다. 지면 텍스처의 출처와 사용 조건은 `assets/RockyGravel`과 `assets/FrontierAsphalt`에 포함되어 있습니다.
