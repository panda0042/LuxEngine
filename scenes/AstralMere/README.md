# 성륜의 호수 · Astral Mere

빙하호를 가로지르는 석교 끝에 황금 천체 관측기가 서 있다. 중앙의 수정에 공명을 일으켜 금륜과 빛의 파동을 관찰할 수 있는 실시간 3D 데모다.

## 독립 실행

Windows x64에서 압축을 모두 풀고 `AstralMere.exe`를 실행한다. 옆의 DLL, 셰이더와 assets 폴더를 함께 유지한다. 처음 실행하거나 품질을 바꿀 때 GPU 파이프라인과 재질이 준비되는 동안 잠시 멈출 수 있다.

기본은 높음 모드와 1600×900 창이다. 1번에서 시작해 Space로 공명을 일으킨 뒤 5번에서 수면에 반사된 햇빛을 보고, T를 눌러 해 질 녘으로 바꿔 보자. 자동 비행 중에도 시점과 품질을 바꿀 수 있다.

| 입력 | 동작 |
|---|---|
| Space | 수정 공명, 고리 회전과 수면 위 광파. 약 6초 후 다시 사용 |
| 1 · 2 · 3 · 4 · 5 | 성륜 정면 · 첨탑 · 호수 상공 · 수정 근접 · 수면 |
| F | 자동 비행 시작 또는 현재 위치에서 수동 비행으로 전환 |
| WASD · Q/E | 수평 이동 · 하강/상승 |
| 우클릭 드래그 또는 IJKL | 방향 조절 |
| 왼쪽 Shift | 빠른 이동 |
| T | 햇빛과 황혼 전환 |
| F1 · F2 · F3 | 균형(TAA) · 높음(DLSS Quality 및 RT 요청) · 시네마틱(DLAA 및 RT 간접광 요청) |
| P · M | 장치·수면·자동 비행 일시정지 · 소리 켜기/끄기 |
| R · Esc | 정면으로 복귀 · 종료 |

하드웨어에 따라 실제 적용되는 광선 추적 및 업스케일링 기능이 달라진다. 성능이 부족하면 F1을 누른다. 자유 비행 카메라는 구조물과 충돌하지 않는다.

## 실행 예시

```powershell
.\AstralMere.exe --tour --twilight --quality high
.\AstralMere.exe --quality balanced --size 1280 720
.\AstralMere.exe --quality cinematic --size 1920 1080 --view 5 --capture lake.ppm
.\AstralMere.exe --quality cinematic --size 1920 1080 --sequence frames
```

`--sequence`는 비어 있는 폴더에 30fps 기준 24초 분량의 PPM 720장을 저장한다. 1080p에서 약 4.5GB가 필요하다. 영상용 연출은 6초마다 카메라를 전환하고 7초에 공명, 18초에 황혼을 적용한다. 동봉된 음악은 24초 루프로 제작했으며 영상에는 7초에 종소리를 더했다.

## 엔진 작업공간

저장소에서는 샘플 옵션을 켜서 빌드한 LuxEditor 또는 LuxPlayer에서 `scenes/AstralMere/AstralMere.lux`를 연다. LuxEditor의 게임 뷰에서 기본 카메라로 확인할 수 있다. 카메라 5개, 점광원 16개와 환경 설정을 씬에 저장했다. 유적·수면·설산은 `lux.astral-mere` 렌더 레이어가 생성한다. 레이어 등록이 없는 범용 플레이어에서 이 파일만 열 수는 없다. 자유 비행과 공명 조작 및 배경 음악은 독립 실행본에 포함된다.

독립 실행본은 이 저장소에서 해당 디렉터리의 CMake 프로젝트를 설치 SDK에 연결해 빌드한다. 새 SDK의 LuxEngine_DIR, 의존성 SDL3와 Jolt, stb 헤더가 필요하다. 엔진 루트의 samples/AsterRidge 지형·수면과 samples/Common 캡처 코드를 사용한다. `--export new.lux`로 현재 설정에 맞춘 새 씬 파일을 만들 수 있다.

## 제작 및 출처

- 천체 고리, 금속 장식, 첨탑, 깃발, 제단, 석교, 수정 및 입자는 Temple.hpp의 절차적 메시다.
- 음악과 종소리는 이 데모용으로 합성했다. Score.py는 NumPy와 SciPy로 두 WAV 파일을 생성하며 실행 시 Python은 필요 없다.
- 지형 및 수면은 LuxEngine의 Aster Ridge 샘플을 재사용한다. 눈과 얼음은 BakeSnow.py로 생성한 텍스처다.
- 호수의 반사 환경은 Poly Haven의 Lakeside Sunrise, 바위는 Tropical Rock, 가문비나무는 tevy의 CC0 자료를 사용한다. 각 에셋 폴더에 출처와 사용 조건을 포함했다. 기타 라이브러리 고지는 licenses 폴더에서 확인할 수 있다.
