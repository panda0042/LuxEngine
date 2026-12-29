# Tidal Cove

LuxEngine 해안 샘플이다. `SampleTidalCove --ocean`으로 낮 바다를, `SampleTidalCove --ocean --sunset`으로 노을을 연다. 창 테두리를 끌거나 최대화하면 현재 크기에 맞춰 화면 비율을 다시 계산한다. 인자 없이 실행하면 돌과 모래를 보여 주는 38.8초 시연으로 시작한다. 이때도 8번을 누르면 바다로 이동한다. 실행 파일과 같은 폴더의 셰이더, 공유 라이브러리와 assets를 함께 유지한다.

LuxEditor와 LuxPlayer에서는 `TidalCoveReef.lux`로 암초의 물보라를, `TidalCoveSunset.lux`로 노을을 확인한다. 설치본에서는 두 씬 모두 실행 파일 옆 `scenes`에 있다.

**먼저 살펴보기**　0번으로 암초가 있는 곳에 가서 파도가 두 번 정도 지나갈 때까지 기다린다. 파도가 높이 올라왔을 때 P로 멈추고 H를 누르면 같은 파도에 적용한 후처리를 비교할 수 있다. 다시 P를 누르고 9번으로 바꾸면 파도가 물러난 자리에 남는 얇은 막과 거품이 보인다. T로 낮과 노을을 전환할 때는 환경맵을 준비하는 시간이 걸릴 수 있다.

| 키 | 동작 |
|---|---|
| 4 | 거품 근접 카메라로 전환. 자동 시연 중 다시 누르면 원래 시점으로 복귀 |
| 5 | 돌이 모래를 누르고 낱알이 튀는 순간을 4배 느리게 관찰 |
| 6 | 젖은 덩어리가 8개 낱알로 갈라지는 장면을 40배 느리게 관찰 |
| 7 | 모래밭의 입체 낱알을 최대 밀도로 표시 |
| 8 | 바위와 청록색 파도가 있는 바다 시연 |
| 9 | 파도 아래에서 솟고 흩어지는 거품과 기포를 근접 관찰 |
| 0 | 암초에 부딪혀 솟는 물보라를 관찰 |
| T | 바다 시연에서 낮과 노을 전환 |
| H | 바다 시연에서 새 후처리와 기존 후처리 비교 |
| F11 | 현재 모니터의 전체 화면과 창 모드 전환 |
| G | 촘촘한 해안 격자 전체에서 낱알의 거리별 생략을 켜거나 끄기 |
| 1, 2, 3 | 해안, 물속, 태양으로 카메라 이동 |
| F | 자동 시연과 직접 조작 전환 |
| 마우스 오른쪽, WASD, Q, Z | 시점 회전, 이동, 하강, 상승 |
| 왼쪽 버튼 | 돌을 잡아 끌고 놓기 |
| E, Space | 돌을 회수하거나 던지기 |
| P, R, M, Esc | 일시 정지, 초기화, 음소거, 종료 |

## 해상도와 재현

PowerShell에서 실행 파일이 있는 폴더로 이동한다. 바다 시연은 `--ocean`, 모래밭은 `--field`, 돌 충돌은 `--sand`, 단일 덩어리 파쇄는 `--fracture`로 시작한다. 기본 시연의 4K 연속 촬영은 초당 30장씩 1,164장의 원본을 저장하며 약 29GB가 필요하다.

```powershell
.\SampleTidalCove.exe --windowed --ocean --size 1280 720
.\SampleTidalCove.exe --windowed --reef --sunset
.\SampleTidalCove.exe --fullscreen --ocean
.\SampleTidalCove.exe --ocean --size 1920 1080
.\SampleTidalCove.exe --bubbles --size 1920 1080
.\SampleTidalCove.exe --ocean --time 2.6 --capture day.ppm
.\SampleTidalCove.exe --ocean --time 2.6 --plain-post --capture original-grade.ppm
.\SampleTidalCove.exe --reef --benchmark --size 1920 1080 --frames 480
.\SampleTidalCove.exe --sand --all-grains
.\SampleTidalCove.exe --field --benchmark --frames 120
.\SampleTidalCove.exe --sand --size 3840 2160 --sequence impact --frames 180
.\SampleTidalCove.exe --fracture --size 3840 2160 --sequence grains --frames 210
.\SampleTidalCove.exe --foam --size 3840 2160
.\SampleTidalCove.exe --time 25 --size 1280 720 --capture shallow.ppm
.\SampleTidalCove.exe --size 3840 2160 --sequence frames
.\SampleTidalCove.exe --foam --size 3840 2160 --sequence bubbles --frames 210
```

기본 렌더링은 TAA를 사용하며 DLSS는 지원 장치에서 `--dlss`로 선택한다. 캡처에는 새 PPM 파일 이름을 지정하고 연속 촬영에는 빈 디렉터리를 사용한다. 자동 촬영과 벤치마크는 기본 1920×1080 숨김 창에서 실행한다. 수막은 시뮬레이션 시간에 따라 초당 30회 갱신한다. 촬영할 때 에셋 준비 이후의 첫 시간축 표본을 맞춘다. 단일 캡처에는 카메라 이동에 따른 이전 프레임의 TAA 정보가 없어 연속 촬영과 약간 다를 수 있다.

`--benchmark`는 에셋 준비 후 30프레임을 예열하고 `--frames`로 지정한 프레임을 측정한다. CPU 제출 시간에는 시뮬레이션, 지형 준비, 드로우 제출을 포함한다. GPU 시간과 겹칠 수 있다. `bed_grains`는 시야와 교차한 지형 구역에 제출된 바닥 낱알 수다. 화면 가장자리, 다른 물체 뒤, 수면 아래의 낱알을 포함한다. `particles`는 따로 움직이는 덩어리와 분리된 낱알의 현재 합계이고 `fractures`는 누적 파쇄 횟수다.

`interval_ms`는 연속 프레임 제출 완료 콜백 사이의 평균 경과 시간이다. `interval_p50_ms`, `interval_p95_ms`, `interval_p99_ms`는 이 간격의 백분위수이고 `over_16ms`와 `over_33ms`는 각각 16.67ms, 33.33ms를 넘긴 횟수다. 디스플레이의 실제 스캔아웃 시간과는 다르다. `reef_drops`는 마지막 프레임에 수면 위에 남은 암초 물방울 수다.

## 구현 범위

돌과 모래는 높이장과 접촉 계산으로 상호작용한다. 충돌에 반응하는 낱알은 최대 8,192개까지 예약한다. 분리 전에는 여러 낱알을 한 물체로 적분하고, 부서지면 각 낱알이 중력·저항·마찰·접촉으로 움직인다. 젖은 덩어리의 결합이 풀리는 과정이며 광물 결정 자체의 균열 해석은 포함하지 않는다.

7번 시점은 보이는 바닥 전체에 삼각형당 2,048개의 입체 낱알을 배치한다. 지형 삼각형의 기울기와 높이가 바뀌면 낱알 층도 함께 변한다. 지면에 붙은 낱알은 8가지 메시를 재사용해 인스턴싱한다. 6번 확대 실험의 바닥에는 별도로 18,496개의 고정 입체 낱알을 배치한다.

해안 바닥 전체에 월드 좌표를 기준으로 미세 입자 재질을 적용한다. 일반 시점에서는 근거리에서 입체 낱알을 추가하고 픽셀보다 작은 세부는 필터링한 색·법선·거칠기 맵으로 표현한다. `--all-grains` 또는 G 키로 6.66m × 6.66m의 정밀 격자에서 거리에 따른 생략을 해제한다. 이때도 카메라 밖의 구역은 그리지 않는다. 넓게 보이는 시점에서는 GPU 부하가 크게 증가할 수 있다.

8·9·0번 시점은 하나의 시뮬레이션을 공유한다. 해안에 비스듬히 들어오는 파동과 너울을 합성하고 파봉 앞의 낙차를 따라 16줄로 구성된 별도 수면 메시를 말아 올린다. 암초 주변의 수위 변화가 물보라를 일으킨다. 물방울은 초기 속도와 중력, 바람에 따라 날아가며 수면에 가려지면 사라진다. 거품은 수면 상승과 유속에 반응하며 두께와 평균 나이를 저장한다. 해변에서는 젖은 모래가 서서히 마르고 잔자갈과 조개가 드러난다.

기본 수위와 카메라의 수중 판정은 높이장을 사용한다. 파봉의 말린 부분과 작은 물방울에는 독립 충돌체가 없다. 물의 압력과 부피를 모두 푸는 유체 해석은 포함하지 않는다. 굴절은 화면의 깊이를 반복 조회하므로 화면 밖이나 가려진 물체의 뒷면은 근사값을 사용한다.

낮과 노을의 태양 방향은 각 4K 환경맵에서 측정한 밝은 지점에 맞췄다. 빛 번짐과 지역 노출, 선형 색 보정, ACES 이후 17³ 색 변환표를 적용한다. `--plain-post` 또는 H는 파도와 조명은 그대로 유지하고 후처리만 이전 설정으로 바꾼다. `BuildGrade.py`에서 두 변환표를 재생성할 수 있다. [노을 환경맵 원본](https://polyhaven.com/a/rocky_ridge_puresky)은 Greg Zaal과 Jarod Guest의 CC0 자료다.

LuxEditor와 LuxPlayer에서는 같은 빌드의 `scenes/TidalCoveOcean.lux`, `TidalCoveReef.lux`, `TidalCoveSunset.lux`, `TidalCove.lux`, `TidalCoveField.lux`, `TidalCoveGrains.lux`를 열 수 있다. 저장된 카메라를 사용하며 키보드 조작과 자동 시점 이동은 독립 실행 샘플에서 제공한다. 에셋 출처는 `assets/LICENSES.txt`와 각 에셋의 라이선스 파일을 참조한다. 돌 입수 효과음은 이 샘플용으로 합성했다.

## 설치 SDK 빌드

저장소 루트에서 최신 셰이더를 포함한 SDK와 의존성 경로를 준비한다. 일반 엔진 빌드의 `SampleTidalCove` 타깃도 사용할 수 있다.

```powershell
cmake -S samples/TidalCove -B build/CoveSdk -G Ninja -DCMAKE_BUILD_TYPE=Release "-DLuxEngine_DIR=$env:LuxEngine_DIR"
cmake --build build/CoveSdk
ctest --test-dir build/CoveSdk --output-on-failure
```
