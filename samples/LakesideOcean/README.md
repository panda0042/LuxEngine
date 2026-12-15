# Lakeside at Noon sample

This scene uses a 128 × 128 GPU FFT lake with a sloping shore, foreground rocks, conifers, and Jolt buoys. A normal map adds capillary ripples over the spectral waves. The water pass uses dielectric Fresnel reflectance, depth-based absorption, shore and crest foam, and hardware reflection and refraction on DXR 1.1 and Vulkan ray-query devices.

```sh
cmake --build out --target SampleLakesideOcean
out/bin/SampleLakesideOcean
```

- **Space** pauses the waves and camera motion.
- **F** toggles height fog.
- **R** toggles hardware reflection and refraction for nearby water.
- **C** toggles Radiance Cascades when hardware ray queries are available.
- **Escape** closes the sample.

Use a fixed simulation tick and camera to compare rendering changes. The sample waits for the sky and water reflection to load, saves a PPM image, and reports the number of virtual shadow pages and ray-traced passes.

```sh
out/bin/SampleLakesideOcean --capture lake.ppm --tick 120 --view default
out/bin/SampleLakesideOcean --capture shore.ppm --tick 120 --view shore
out/bin/SampleLakesideOcean --capture waterline.ppm --tick 120 --view waterline
out/bin/SampleLakesideOcean --capture raster.ppm --tick 120 --rt off
```

The default capture tick is 120, which is two seconds of simulation. The sample accepts ticks from 0 through 600.

Run `SampleLakesideOcean --benchmark --rt on` and `--benchmark --rt off` on a backend with GPU timestamp support. The sample warms up for 120 frames and reports observed frame rate, GPU time, and frame submission intervals over 240 completed frames. With a swimmer asset, `--benchmark-paced` uses a native VSync interval on supported backends and display-aware software pacing elsewhere.

## 청록빛 해안

`--beach`를 선택하면 밝은 모래, 젖은 해안 띠, 화강암, 야자수가 있는 열대 해안을 렌더링합니다. 얕은 수심에 맞춰 굴절 광로를 줄이고, 포말과 해저 카우스틱을 월드 좌표에 고정합니다. 바다의 쇄파와 해안선의 포말을 함께 표현합니다. Jolt의 정적 해저 콜라이더는 화면에 보이는 해안과 같은 높이 함수를 사용합니다. 부표가 움직이는 수면으로 진입하는 위치와 상대 속도로 물보라와 잔거품을 발생시킵니다.

- 기본 시점에서는 `WASD`로 해안을 걷고, 낮은 쇄파 시점(`--view breakers`)에서는 `WASD`로 자유롭게 이동합니다. 마우스 오른쪽 버튼을 누른 채 드래그하면 시점을 돌립니다.
- 낮은 쇄파 시점에서 `Q`는 하강, `E`는 상승, `Shift`는 빠른 이동, `Ctrl`은 느린 이동입니다. `Home`을 누르면 처음 구도로 돌아갑니다.
- `V`는 기본, 해안, 낮은 쇄파, 수직 항공 시점을 순환합니다. `P`는 앞쪽 부표에 위쪽 임펄스를 주어 재입수 반응을 볼 수 있게 합니다.
- `--ocean-grid 128|256`으로 FFT 격자를 선택합니다. 기본 해변 모드는 256을 사용합니다. `R`은 수면 반사·굴절과 방향광의 하드웨어 그림자를 전환합니다.

가까운 해안 바위는 2K 촬영 기반 PBR 맵을 1.5m 길이로 삼면 투영합니다. 배포 폴더에서 맵을 찾을 수 없으면 절차 재질을 사용합니다. [Rock 3 · Rob Tuytel · CC0](https://polyhaven.com/a/rock_3)

```powershell
.\SampleLakesideOcean.exe --beach --size 1920x1080
.\SampleLakesideOcean.exe --beach --size 1920x1080 --view waterline --capture beach.ppm --tick 120
.\SampleLakesideOcean.exe --cinematic --view aerial --capture surf.ppm --tick 120
.\SampleLakesideOcean.exe --cinematic --view aerial --sequence surf-frames --frames 180
.\SampleLakesideOcean.exe --cinematic --view breakers --size 1920x1080 --dlss quality
.\SampleLakesideOcean.exe --beach --size 1920x1080 --benchmark --ocean-grid 128
.\SampleLakesideOcean.exe --beach --size 1920x1080 --benchmark --ocean-grid 256
.\SampleLakesideOcean.exe --beach --smoke-test
```

## 황혼의 해안

`--view shallows`는 수면과 바닥 무늬를 함께 검사하는 근접 시점입니다. 실행 중에는 쇄파 자유 카메라와 같은 이동·회전 조작을 사용합니다. 같은 구도의 캡처는 `--cinematic --view shallows --tick 190 --capture shallows.ppm`으로 재현할 수 있습니다.

해변의 잔물결은 2048×2048 선형 RGBA 텍스처를 사용합니다. RGB에는 방향 분포가 다른 세 파장 대역의 노멀을, 알파에는 기포 피복률을 저장합니다. 모래·암석과 함께 배포되는 원본 PBR 이미지와 이 노멀 맵은 빌드 시 샘플 자산 폴더로 복사됩니다. 잔물결 텍스처를 다시 만들려면 NumPy와 Pillow가 있는 환경에서 저장소 루트 기준 `python samples/LakesideOcean/BakeCapillaryMap.py samples/Assets/LakesideOcean/coastal-capillary.png`를 실행합니다.

시네마틱 모드의 미세 물보라는 최대 8개 국소 안개 볼륨으로도 조명을 받습니다. `M`은 국소 해무, `F`는 전체 안개를 전환합니다. `--sea-mist off`로 동일한 구도에서 해무를 비교할 수 있습니다. FFT 거품의 반감기는 `--foam-half-life 1.35`초가 기본이며 0을 주면 순간 압축으로 생성된 백파만 남습니다. [연구 근거와 엔진 API](../../docs/WaterSurface.md#해무와-잔류-백파)

`--cinematic`은 촬영한 4K HDR 하늘의 태양 위치에 방향광을 맞춥니다. 해변에는 사진으로 스캔한 암석과 2K 모래 알베도·노멀·거칠기 맵을 사용합니다. GPU FFT 파도 위로 하늘과 지형을 레이 트레이싱하고, 수면 반사의 시간 필터와 다중 해상도 블룸, 색보정을 적용합니다.

```powershell
.\SampleLakesideOcean.exe --cinematic --size 2560x1440
.\SampleLakesideOcean.exe --cinematic --size 3840x2160 --capture coast.ppm --dlss on
.\SampleLakesideOcean.exe --cinematic --size 3840x2160 --capture coast-quality.ppm --dlss quality
.\SampleLakesideOcean.exe --cinematic --size 3840x2160 --capture coast-taa.ppm --dlss off
```

Windows D3D12에서는 작업공간의 SDK를 사용하는 빌드에서 출력 해상도의 NVIDIA DLAA를 우선 선택합니다. `--dlss quality`는 장면을 SDK가 선택한 낮은 내부 해상도로 렌더링하고 출력 해상도로 업스케일합니다. SDK를 준비하려면 저장소 루트에서 `python Tools/SetupDlss.py`를 실행한 뒤 CMake 구성을 갱신합니다. 지원 장치가 없으면 엔진의 TAA로 렌더링합니다. 캡처와 벤치마크에서 `--dlss on` 또는 `--dlss quality`를 명시하면 DLSS 패스가 실행되어야 성공합니다. `--post off`는 블룸과 색보정을, `--rt off`는 레이 트레이싱을 끕니다.

하늘과 해안 재질은 Poly Haven의 CC0 자료입니다. [하늘](https://polyhaven.com/a/wasteland_clouds_puresky) · [암석과 모래의 출처 및 해시](../Assets/TropicalCoast/source-manifest.json)

## 황혼 해안 쇼케이스

`--showcase`는 촬영 기반 2K 모래·암석 재질, HDR 하늘, GPU FFT 파도와 해안 쇄파, 백파와 볼류메트릭 해무를 함께 보여 줍니다. 부표는 Jolt 부력과 해저 충돌을 사용하며, 발광 렌즈와 점광원이 부표를 따라 움직입니다. 블룸, 로컬 노출, 색보정으로 해질녘 화면을 조정합니다.

```powershell
.\SampleLakesideOcean.exe --showcase
.\SampleLakesideOcean.exe --showcase --view breakers --size 1920x1080 --tick 180 --capture twilight.ppm
.\SampleLakesideOcean.exe --showcase --view shallows --size 1920x1080 --tick 190 --dlss off --capture native.ppm
```

기본값은 네이티브 1280×720, TAA, 128×128 FFT 격자이며 DLSS와 레이 트레이싱은 꺼져 있습니다. 기본 수면은 화면 공간 굴절과 환경 반사를 사용합니다. `R` 또는 `--rt on`으로 수면 반사·굴절에 레이 트레이싱을 켤 수 있습니다. `--size WIDTHxHEIGHT`와 `--ocean-grid 256`으로 해상도와 파도 격자를 바꿉니다. `--post off`는 블룸·로컬 노출·색보정을 끕니다. `--benchmark`는 GPU 시간, CPU 시뮬레이션, 업로드 대기와 프레임 제출 간격을 측정합니다.

`--uncapped`는 자유 카메라에서도 VSync와 프레임 제한을 끕니다. 제한을 건 비교는 `--benchmark-paced`로 실행합니다.

`--showcase --view breakers`로 해안과 수면 위를 자유롭게 움직이는 카메라를 엽니다. 마우스 오른쪽 버튼을 누른 채 시점을 돌리고 **WASD**로 이동합니다. **Q/E**는 하강·상승, **Shift/Ctrl**은 빠른·느린 이동입니다. **V**는 시점을 바꾸고 **P**는 첫 부표에 위쪽 힘을 가합니다. **N**은 해랑이 훈련소 샘플에서 제공하는 파도 소리의 반복 재생을 전환합니다. [오디오 출처](../HaerangBootCamp/Assets/CREDITS.txt)

## 해랑이 수영

`--swimmer PATH.fbx`로 모델을 지정하거나 실행 파일 옆 `assets/HaerangSwim/swimmer.fbx`에 모델과 텍스처를 두면 지형이 없는 열린 바다와 캐릭터 카메라가 활성화됩니다. 카메라 주변에 FFT 수면 패치를 배치하며, 해랑이는 물 위에서 평영하거나 제자리에서 물을 밟습니다. 마우스 오른쪽 버튼을 누른 채 드래그하면 카메라가 회전합니다. 휠로 확대·축소하고 **Home**으로 카메라를 초기화합니다. **WASD**는 카메라 방향을 기준으로 이동합니다.

`--sequence DIRECTORY`는 60 Hz 시뮬레이션으로 연속 PPM을 캡처합니다. 기본 180장을 `--frames COUNT`로 바꾸고, `--tick`으로 첫 프레임의 시점을 정합니다. 해랑이 시점의 캡처에는 `--pitch RADIANS`로 위에서 내려다보는 각도를 지정할 수 있습니다.

**V**는 넓은 파도 보기와 해랑이 따라가기 시점을 전환합니다. 바다 프리셋은 256×256 FFT 수면에 세 방향의 너울과 높이 계수 3.60의 쇄파를 더합니다. 마루에서 튄 물보라는 중력에 따라 떨어지고, 닿은 곳에 잔거품을 남겨 수면을 따라 퍼집니다. 파봉과 낙수가 포말의 범위를 정하고, 2048×2048 수면 맵의 알파가 얇은 기포막과 물이 비치는 틈을 표현합니다.

OpenCV와 NumPy를 사용하는 Python으로 저장소 루트에서 구름 환경맵을 다시 생성할 수 있습니다.

```sh
python samples/LakesideOcean/PrepareCoastalSky.py samples/Assets/LakesideOcean/lakeside_physical_noon.hdr samples/Assets/LakesideOcean/coastal_clouds.hdr
```

Blender로 전달받은 해병대 모델을 열고 자동 실행을 끈 상태에서 아래 스크립트를 실행하면 별도 수정본과 엔진용 FBX 및 텍스처를 생성합니다.

```powershell
blender --disable-autoexec -b "원본.blend" --python-exit-code 1 --python samples/LakesideOcean/PrepareSwimmer.py -- "수정본.blend" "assets/HaerangSwim/swimmer.fbx"
```

The lake samples a 256-pixel-per-face water-only reflection cube from `Render3DSettings::waterReflection`. Its 2,048 × 1,024 Radiance panorama was area-filtered in linear light from the official 4K EXR with `tools/PrepareHdrEnvironment.py`. The fourfold reflection intensity compensates for the −2 EV encoding adjustment. The asset manifest records the source and digest. [Radkow Lake by Grzegorz Wronkowski](https://polyhaven.com/a/radkow_lake)

The shoreline uses a 4K albedo map and 2K tangent-space normal and linear roughness maps from Poly Haven. UVs repeat the material at its documented 1.8 m scale. [Rocky Gravel by Dimitrios Savva and Dario Barresi](https://polyhaven.com/a/rocky_gravel)

The sky and diffuse lighting use a separate panorama baked with `BakeAtmospherePanorama`. Its sun is 38.2° above the horizon and aligned with the reflected photograph. The nearly neutral directional light and light blue height haze model a clear noon rather than sunrise colors.
