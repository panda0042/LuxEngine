# Northlight Cape · 노스라이트 곶

`SampleLakesideOcean`은 낮은 파도 시점에서 등대와 현무암 해안을 바라보며 시작합니다. 이전 호수·열대 해안과 수영 캐릭터는 실행 경로에 없습니다. 빌드 타깃과 실행 파일 이름은 기존 빌드 명령과의 호환성을 위해 유지합니다.

```powershell
cmake --build out --target SampleLakesideOcean
.\out\bin\SampleLakesideOcean.exe
.\out\bin\SampleLakesideOcean.exe --view beacon
.\out\bin\SampleLakesideOcean.exe --weather squall
```

- **마우스 오른쪽 버튼 + 드래그**, **WASD**: 쇄파 시점에서 자유 비행, 기본 시점에서 해안 걷기. 비행 중 **Q/E**로 하강·상승하고 **Shift/Ctrl**로 속도를 조절합니다.
- **V**: 쇄파 → 등대 선회 → 항공 → 걷기 → 해안. **Home**은 시작 구도, **Space**는 일시 정지, **Esc**는 종료입니다.
- **P**: 앞쪽 부표에 힘을 가합니다. **N**은 파도 소리, **F**는 안개, **M**은 해무, **R**은 레이 조명을 전환합니다. **C**는 지원되는 Vulkan 장치에서 Radiance Cascades를 전환합니다.
- `--view breakers|beacon|aerial|default|shore|waterline|shallows` 중 하나를 선택합니다. `shallows`는 얕은 물 관찰용, `aerial`은 기본 세로 구도입니다.
- `--weather sunset`은 낮은 햇빛과 반사를, `--weather squall`은 동적 대기·구름·강수·표면 젖음과 강한 바람을 사용합니다.

## 공통 엔진과 장면의 역할

`Northlight.cpp`에서 해안선과 해저, 먼 섬, 현무암 기둥과 자갈, 등대와 관사, 갈매기, 등부표를 정점과 인덱스로 생성합니다. 다른 샘플의 모델, FBX, glTF, 프리팹이나 씬을 불러오지 않습니다. 모래와 바위의 표면 무늬, 환경 조명, 잔물결과 소리는 별도 자료입니다.

- 공통 `OceanSpectrum`과 `WaterSurface`를 사용합니다. GPU 역 FFT와 쇄파를 렌더링하고 같은 시각의 CPU 수면 높이·속도로 ECS와 Jolt의 부표를 움직입니다. 지면과 물리 충돌체는 `Northlight::Bed`를 공유합니다. [해무와 잔류 백파](../../docs/WaterSurface.md#해무와-잔류-백파)
- 렌더러는 PBR 재질, 수면 반사와 굴절, 발광 렌즈와 점광원, 접촉 그림자, GTAO, 국소 해무, 블룸·로컬 노출·색보정을 처리합니다. 하드웨어 레이 쿼리가 가능하면 그림자·반사·굴절·간접광을 사용합니다. D3D12의 간접광 디노이저와 시간 누적, Vulkan 전용 ReSTIR·Radiance Cascades·레이 포그는 [백엔드 지원 조건](../../docs/RayLighting.md)에 따릅니다.
- 기본 `--showcase`는 1920×1080, FFT 256×256입니다. DLSS 지원 시 Quality를 자동 선택하며 미지원 시 TAA를 사용합니다. `--dlss off`로 네이티브 TAA, `--taa off --dlss off`로 시간 누적 없는 비교가 가능합니다. `--rt off`는 레이 조명을 끕니다. `--beach`와 `--cinematic`은 같은 지형의 비교용 프리셋입니다.
- `--size WIDTHxHEIGHT`, `--ocean-grid 128|256`, `--foam-half-life 0..60`, `--sea-mist off`, `--post off`로 조건을 바꿉니다. 쇼케이스의 거품 반감기는 1.35초입니다. `--benchmark`는 120프레임 예열 뒤 240개 GPU 표본을 집계합니다. `--benchmark-paced`는 프레임 제한을 적용합니다.

## 캡처와 검증

`--capture`는 새 파일에만 기록합니다. `--sequence`는 새 폴더나 빈 폴더에 60Hz 시간 간격으로 PPM을 기록합니다. `--tick`은 0~600, 기본 120이며 `--frames` 기본값은 180입니다. 재질·환경맵 로딩과 시간 이력 준비를 기다립니다.

```powershell
.\SampleLakesideOcean.exe --view breakers --tick 80 --capture crest.ppm
.\SampleLakesideOcean.exe --view breakers --tick 180 --capture wash.ppm
.\SampleLakesideOcean.exe --view shallows --tick 190 --capture shallow.ppm
.\SampleLakesideOcean.exe --view beacon --tick 90 --frames 180 --sequence beacon-frames
```

D3D12 시각 검사에는 위 세 정지 화면을 `--size 1920x1080 --ocean-grid 256 --rt on --dlss quality`로 캡처하고 `python samples/LakesideOcean/CheckShowcase.py crest.ppm wash.ppm shallow.ppm`으로 비교합니다. 암석의 암부, 포말의 밝은 면적과 얕은 물의 국소 대비를 검사하며 실제 거품의 물리량을 측정하지는 않습니다. CTest `SampleLakesideOcean_northlight`는 카메라·날씨·조명과 잘못된 옵션을, `SampleLakesideOcean_output`은 기존 출력 보호와 재시도를 검사합니다.

## 자료

[모래](../Assets/TropicalCoast/source-manifest.json) · [암석](../Assets/TropicalRock/source-manifest.json) · [HDR 하늘](../Assets/LakesideOcean/cinematic-sky.json) · [파도 소리](../Assets/LICENSES.txt). 모래와 암석의 알베도·노멀·거칠기 맵은 필수입니다. 2048×2048 잔물결 맵은 `BakeCapillaryMap.py`로 만들며 파일이 없을 때 실행 중 생성합니다.
