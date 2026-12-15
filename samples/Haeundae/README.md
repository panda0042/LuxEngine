# 부산 해운대

해안선과 수면, 도심, 해변 시설을 코드로 생성하는 LuxEngine C++ 샘플이다. 미포와 동백섬 사이를 자유롭게 이동한다. 단위는 미터다. +X는 외해, +Z는 동백섬 쪽이다.

## LuxEditor에서 열기

저장소에서 샘플을 포함해 에디터를 빌드하면 다음 명령으로 실제 해운대 씬을 연다. 저장소 루트에서 실행한다.

```powershell
cmake --build build/winter-release --target LuxEditor
./build/winter-release/bin/LuxEditor.exe --scene ./samples/Haeundae/Haeundae.lux --game-view
```

`Game` 탭에서는 기본 카메라의 움직이는 수면을 본다. `Scene - 3D`에서는 마우스 오른쪽 버튼과 WASD로 이동한다. 계층에서 `5 · 모래와 조개` 등 카메라 하나를 선택하고 속성의 **선택 카메라 시점으로 보기**를 누르면 해당 구도로 이동한다. 게임 카메라를 바꾸려면 **게임 기본 카메라**를 지정한다.

`Haeundae.lux`는 카메라 9개와 렌더 설정, `lux.haeundae` 레이어 식별자를 저장한다. 해안과 도심, 파라솔, 부표는 독립 샘플과 같은 C++ 코드가 생성하므로 각각의 소품은 계층에서 따로 편집할 수 없다. 에디터에서는 씬의 조명과 카메라를 편집하거나 새 엔티티를 배치할 수 있다. 이 씬은 샘플을 포함해 빌드한 LuxEditor와 LuxPlayer 및 에셋이 필요하다. 별도 SDK 소비자는 `SceneLayer.cpp`와 해운대 월드 소스를 함께 링크해야 한다. `.lux` 파일만 복사하면 이 레이어를 사용할 수 없다.

## 독립 샘플 실행

```powershell
cmake --build build/winter-release --target SampleHaeundae LuxHaeundaeTests LuxSandSurfaceTests
Push-Location build/winter-release/bin
./SampleHaeundae.exe --size 1920x1080 --aa quality --uncapped
./SampleHaeundae.exe --view west --sunset
./SampleHaeundae.exe --view sand --aa dlaa
./SampleHaeundae.exe --view shore --sound
./SampleHaeundae.exe --tour
Pop-Location
```

기본 설정은 1920×1080이다. 지원 장치에서는 DLSS Quality와 하드웨어 광선 추적을 사용한다. 업스케일러가 없으면 엔진 TAA를 사용한다. 명시적으로 요청한 DLAA나 DLSS를 사용할 수 없으면 오류를 반환한다. `--aa taa`로 기본 해상도의 TAA를 선택할 수 있다.

| 조작 | 동작 |
| --- | --- |
| 1, 2, 3 | 미포와 엘시티, 해변 상공, 동백섬 |
| 4, 5, 6 | 수면, 모래 입자, 마린시티 |
| 7, 8, 9 | 파라솔, 외해에서 해변 보기, 물가 |
| 마우스 오른쪽 버튼을 누르고 이동 또는 IJKL | 시선 회전 |
| WASD, Q와 E | 이동과 고도 조정 |
| 왼쪽 Shift, 왼쪽 Ctrl, C | 가속, 미세 이동, 확대 |
| F, R | 24초 자동 비행 시작 또는 해제, 미포 시점 복귀 |
| G, T | 한낮·노을·구름 전환, DLSS Quality·DLAA·TAA 전환 |
| Space, M, Esc | 시뮬레이션 일시 정지, 파도 소리, 종료 |

## 재현과 검증

```powershell
./SampleHaeundae.exe --view west --time 2.07 --capture west.ppm
./SampleHaeundae.exe --album Day
./SampleHaeundae.exe --sunset --album Dusk
./SampleHaeundae.exe --tour --sequence Tour --frames 720
./SampleHaeundae.exe --view east --aa quality --benchmark --frames 180
./SampleHaeundae.exe --view east --aa quality --benchmark --frames 180 --full-grid
```

`--capture`는 이미 있는 파일을 거부한다. `--sequence`와 `--album`은 새 디렉터리 또는 빈 디렉터리에 쓴다. 한 장을 찍을 때는 시뮬레이션을 지정 시간에 고정한다. 영상은 30Hz로 시뮬레이션 시간을 진행한다. 벤치마크는 파일 출력 없이 준비된 장면에서 48프레임을 예열한다. 각 프레임은 같은 1/30초의 시뮬레이션을 처리하며 실제 표시 간격과 GPU 타임스탬프를 따로 측정한다. 하위 1% FPS는 가장 느린 1%의 표시 간격을 평균한 뒤 역수로 계산한다.

`--full-grid`는 모든 수면 구역을 동일한 256×256 격자로 그려 거리별 인덱스 선택과 비교한다. 두 경로는 GPU FFT를 공유하며 재질·조명·안티앨리어싱이 같다. 광선 추적은 정적 불투명 형상에 대해 반사·굴절·그림자·간접광을 계산한다. 변형되는 FFT 수면 자체와 물보라는 가속 구조에서 제외한다. `shadows` 출력값은 가상 그림자 페이지 수다. 방향광 그림자 활성 여부와 구별한다.

## 관측과 구현 범위

- [해운대구의 해수욕장 안내](https://www.haeundae.go.kr/tour/index.do?menuCd=DOM_000000302001000000)와 [부산시 안내](https://www.busan.go.kr/depart/ahhaewonndae)는 해변 길이를 약 1.5km로 소개한다. 폭은 두 자료의 수치가 달라 [2009~2023년 장기 해빈 관측 연구](https://www.kci.go.kr/kciportal/ci/sereArticleSearch/ciSereArtiView.kci?sereArticleSearchBean.artiId=ART003222234)의 평균 60.18m를 기준으로 정했다. 샘플의 포물선 길이는 약 1,499.73m이며 평균 폭은 59.52m이다.
- [2014년 파랑 관측 자료를 사용한 연구의 표 1](https://jkscoe.or.kr/journal/view.php?number=130)에서 여름 평균 파고 0.59m와 주기 5.33초를 확인했다. 쇄파 주기에는 5.33초를 사용한다. 연안 포말과 파도 변위 진폭은 시각 연출값이다. 96m 크기의 주기 경계 FFT 격자와 해안 쇄파를 결합한다. Jolt는 수면의 높이와 속도를 받아 부력·항력·계류력을 적분한다. 부표 29개는 시연용 배치다.
- [해운대 모래 시료 21점 분석](https://www.mdpi.com/2073-4433/12/6/719)과 [해빈 입경 연구](https://www.extrica.com/article/15131)를 참고했다. 기본 지름 매개변수는 0.36mm다. 57.6mm 범위의 타원형 입자 높이장을 2,048²로 만들고 3.2256m 바탕 재질 위에 56배 반복한다. 작은 입자는 틈새를 채우고 큰 입자는 색과 경사가 다르다. 입자층의 평균 법선 길이와 거칠기의 네제곱 평균으로 원거리 반사 분산을 보존한다. 조개 주변의 일부 굵은 입자는 별도 입체 형상이다. 개별 모래알의 강체 충돌·퇴적 이동과 실제 조석은 모델링하지 않는다. 젖음은 파도의 진행 위상, 지점의 거리와 배수 곡선으로 근사한다.
- [삼우의 외관 설명](https://www.samoo.com/en/project/29047), [포스코이앤씨의 엘시티 제원](https://www.poscoenc.co.kr/ko/business_areas/project.aspx?brpt=114), [부산시설공단의 광안대교 자료](https://bisco.or.kr/gwanganbridge/image/brochure/diamondbridge_brochure.pdf), [한국관광공사의 해안 산책 자료](https://korean.visitkorea.or.kr/detail/rem_detail.do?cotid=fac9c985-8805-4bed-a722-6e1b09340b54)를 참고했다. 엘시티 세 동에는 411.6m, 339.1m, 333.1m를 적용했다. 광안대교 현수 구간에는 200m, 500m, 200m의 경간을 적용했다. 주변 산세와 건물, 해변 시설, 광안대교 위치 및 동백섬 지형은 관측 자료에 기반한 창작 배치다. 지도 측량이나 실시간 해양 예측 용도에는 맞지 않는다.

## 에셋

[한낮과 구름 하늘](../Assets/HaeundaeSky/source-manifest.json), [노을 하늘](../Assets/LakesideOcean/cinematic-sky.json), [모래 바탕](../Assets/TropicalCoast/source-manifest.json), [암석](../Assets/TropicalRock/source-manifest.json)은 Poly Haven의 CC0 에셋이다. 잔물결은 기존 [해안 미세파 생성기](../LakesideOcean/BakeCapillaryMap.py)의 결과를 사용한다. `BakeSurf.py`는 표준 라이브러리로 21.32초 길이의 스테레오 합성 파도 소리를 만든다. 현장 녹음은 사용하지 않았다. 실행에 네트워크는 필요하지 않다.
