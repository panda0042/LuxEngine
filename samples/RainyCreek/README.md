# Rainy Creek

구불구불한 개울과 아치형 목교, 이끼 바위, 양치식물, 숲과 따뜻한 가로등이 있는 LuxEngine 3D 샘플이다. Atanara Engine의 Rainy Creek을 참고해 LuxEngine의 공개 API로 다시 구현했으며, 황혼 프리셋에서는 젖은 지형과 낮게 깔리는 안개를 함께 볼 수 있다.

원본 엔진의 C++·셰이더·렌더 패스·에셋 준비 스크립트는 반입하지 않았다. 사용자가 재사용을 허용한 Poly Haven의 CC0 데이터만 검증하고, 표준 glTF/JPEG/HDR에서 OBJ/PNG/HDR로 독립 변환했다. 원본 엔진이나 개발자의 로컬 경로는 실행·빌드에 필요하지 않다.

## 실행

기존 엔진 구성에서 다음 타깃을 빌드한다. CMake는 에셋을 다운로드하지 않는다.

```sh
cmake --build out --target SampleRainyCreek --parallel 10
./out/bin/SampleRainyCreek
```

멀티 구성 생성기는 `--config Debug`를 추가하고 `out/bin/Debug/`의 실행 파일을 사용한다. SDL과 The Forge를 사용하는 기존 엔진의 Windows/D3D12, macOS/Metal, Linux/Vulkan 경로를 그대로 사용한다. 플랫폼별 실행 여부는 해당 환경에서 별도로 검증해야 한다.

```sh
./out/bin/SampleRainyCreek --validate-assets
./out/bin/SampleRainyCreek --smoke-test
./out/bin/SampleRainyCreek --time 2.5 --frames 48 --capture rainy-creek.png
./out/bin/SampleRainyCreek --preset dusk
```

황혼의 개울과 가로등을 따라 움직이는 시점으로 시작하려면 `--preset dusk --cinematic`을 사용한다. 보조 화면에서 확인할 때는 `--monitor 2`를 추가한다. `--baseline`은 같은 장면을 이전 렌더링 설정으로 시작하고, 실행 중에는 B로 비교할 수 있다.

`--assets PATH`로 다른 배포 위치를 지정할 수 있다. 모든 기본 에셋은 실행 파일 옆 `assets/rainy-creek/`으로 복사한다. 화면 UI와 폰트 의존성은 없다. `--help`는 창이나 GPU를 초기화하지 않는다.

## 조작

| 입력 | 동작 |
| --- | --- |
| 왼쪽 드래그 / 가운데 드래그 | 궤도 회전 / 화면 이동 |
| 마우스 휠 | 확대·축소, 5~24m 제한 |
| Space | 시뮬레이션 일시정지·계속 |
| R / Esc | 시점과 설정 초기화, 시뮬레이션 시간은 유지 |
| L / P / S | 밤·황혼·낮 조명 전환 / 가로등 / 그림자 |
| W / H / G | 비 / 수면 / 바람 |
| J | 거리별 LOD |
| B | 개선 렌더링과 이전 설정 비교 |
| C | 시네마틱 카메라 켜기·끄기 |
| V | 수직 동기화 켜기·끄기 |
| + / - | 노출 조정 |
| 창 닫기 | 종료 |

일시정지 중에도 카메라는 조작할 수 있다. 실행 즉시 장면을 표시하며, 화면 위 패널·버튼·텍스트는 없다.

## 현재 API로 표현한 범위

PBR·HDR 환경광·하늘·방향광·점광원·그림자·톤 매핑을 연결했다. 색상 텍스처는 원본 2048×2048 크기로 업로드하고 전체 밉 체인과 이방성 필터링을 사용한다. 식생은 원본 albedo와 알파를 합친 이진 컷아웃 텍스처에 재질의 알파 임계값과 면적을 보존하는 밉맵을 적용한다. 모델을 재사용하고 거리에 따라 소나무와 통나무의 LOD를 전환한다. 모델·비·수면은 같은 3D 패스의 깊이를 사용하므로 앞의 지형이나 물체가 뒤의 빗줄기를 가린다.

아래 표는 샘플의 렌더링 방식과 확장할 수 있는 효과를 정리한다.

| 필요한 엔진 API | 현재 샘플 구현 |
| --- | --- |
| 물 전용 렌더링 | HDRI 반사, 지원 GPU의 하드웨어 수면 반사, 화면 공간 굴절, 수심 흡수, 해안·Gerstner 파봉 거품 |
| 깊이 검사를 유지하는 알파 블렌딩 | 가느다란 3D 빗줄기를 그리며, 개선 모드는 위치를 연속 갱신 |
| 표면 정점 갱신 | 개선 수면은 28×256 격자와 네 개의 파형으로 계산 |
| 표면 디테일 | 지면 텍스처를 선형 색 공간의 면적으로 평균한 뒤 밝기 차이로 노멀을 생성 |
| 식생 정점 바람 | 뿌리를 기준으로 작은 인스턴스 회전 |
| 발광·블룸 | 가로등 내부의 발광 무늬, HDR 블룸, 물 위의 점광원 하이라이트와 지원 GPU의 발광 반사 |
| 볼류메트릭 포그·TAA | 높이 기반 안개에 가로등 점광원 산란을 더하고, 움직이는 불투명 표면에 시간 안티앨리어싱 적용 |

밤 조명은 황혼 HDR의 환경광 강도를 낮춰 사용한다. 낮 조명은 흐린 낮 HDR을 사용한다. 실제 야간 촬영 HDR이나 원본의 별도 대기 효과를 제공하는 것은 아니다.

## 실시간 렌더링과 벤치마크

개선 모드는 1초 주기로 반복되는 수면을 60개 GPU 메시로 준비해 실시간 재생 중에 재사용한다. 고정 시각 캡처에는 지정한 시각의 수면을 직접 계산한다. 암석과 식생의 텍스처는 초기화 때 한 번 GPU에 올리고 인스턴스에서 직접 공유한다. 실시간 카메라와 식생 바람에는 60Hz 시뮬레이션 틱 사이의 시간을 사용한다.

아래 두 실행은 같은 황혼 설정과 카메라 경로에서 성능 경로만 바꾼다. 72프레임의 준비 구간 후 프레임 시간과 업로드 대기를 출력한다. 벤치마크는 수직 동기화를 끄고 시뮬레이션을 프레임당 1/60초씩 진행한다.

```powershell
SampleRainyCreek.exe --monitor 2 --preset dusk --size 1760x990 --benchmark --frames 360 --unoptimized
SampleRainyCreek.exe --monitor 2 --preset dusk --size 1760x990 --benchmark --frames 360
```

`--benchmark-vsync --trace FILE.csv`를 추가하면 수직 동기화를 켠 벤치마크에서 렌더 종료부터 Present 반환까지 걸린 시간과 프레임별 GPU 계측, 대기를 기록한다. Present 반환은 애플리케이션 제출 이벤트를 기준으로 한다. 시연 창은 `--no-vsync`로 수직 동기화를 끈 채 열 수 있고, `--lamps-off`로 동일한 구도에서 가로등 반응을 비교할 수 있다.

개선 모드의 지면, 젖은 바위, 목교에는 반사 반짝임 억제를 적용하고 랜턴에는 다단계 블룸을 사용한다. `--no-specular-aa`와 `--single-scale-bloom`으로 두 효과를 각각 비교할 수 있다. 벤치마크 CSV는 레이 인스턴스 데이터 버퍼의 할당과 재사용 횟수도 기록한다.

2026-11-30 Windows D3D12의 RTX 5070과 260Hz 모니터에서 황혼 개선 모드 1760×990을 1,800프레임씩 두 번 비교했다. Present 반환 간격 p95는 수직 동기화 켜짐 7.84–9.89ms, 꺼짐 6.17–6.32ms였다. p99는 켜짐 9.08–11.57ms, 꺼짐 9.91–10.21ms였다. 느린 5%의 프레임은 렌더 종료 이후보다 프레임 슬롯을 다시 쓰기 위한 대기가 길었다. 화면에 실제로 표시된 간격은 별도 계측 범위다.

## 구조와 검증

`Public/RainyCreek/`는 선언, `Private/`는 구현, `Tests/`는 회귀 테스트다. 공개 수면 API는 [워터 표면](../../docs/WaterSurface.md)에 정리했다.

```sh
ctest --test-dir out -R 'RainyCreek|SampleRainyCreek' --output-on-failure
python3 tools/PrepareRainyCreekAssets.py --verify
```

카메라 입력의 유한값·각도/거리 제한·프레임 분할 독립성, 지형과 비의 인덱스·법선, 물결의 연속 시간·주기·수면 샘플 조회, 일시정지와 초기화 계약, 에셋 경로·파싱·이미지를 검사한다. GPU 스모크는 카메라·효과 토글·조명 전환·창 크기 변경을 실제로 그리며 GPU 검증 오류를 확인한다. `--time`을 사용하면 캡처의 물결·빗줄기·바람 시간을 고정할 수 있다.

## 에셋 출처와 재생성

출처·저자·CC0 라이선스는 `Assets/LICENSE.txt`, 입력/출력 SHA-256·변환 설정·도구 버전은 `Assets/Provenance.json`, 입력 허용 목록은 `tools/RainyCreekSources.json`에 기록했다. 별도 엔진 전용 `.gmesh/.gtex`는 사용하지 않는다. 이 기록은 독립 검증 기록이며 game-dev 정규 패키지 영수증이 아니다.

일반 빌드에는 변환 도구가 필요 없다. 에셋을 재생성하는 개발 작업에만 NumPy·Pillow·meshoptimizer·OpenCV가 필요하다. 준비 도구는 다운로드를 하지 않으며, 입력 목록에 없는 파일과 심볼릭 링크를 거부하고 새 출력 디렉터리만 만든다.

```sh
python3 tools/PrepareRainyCreekAssets.py --help
```

OBJ의 UV와 PNG는 glTF의 왼쪽 위 원점을 보존한다. 선택한 모델의 재질을 분리하고, 표면 속성 오차를 제한해 메시를 단순화했다.
