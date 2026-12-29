# 3D 재질과 텍스처

`Material3D`의 재질 모드, 텍스처와 샘플링 설정은 씬 JSON에 저장된다. Details에서 편집하고 Undo/Redo, 복사·붙여넣기, 독립 플레이어와 생성 게임 배포에 같은 값을 사용한다. 기존 FBX의 재질을 자동으로 이 형식으로 변환하는 기능은 별도 범위다.

## 재질 모드

Renderer3D의 모든 3D 조명은 금속성·거칠기 PBR을 사용한다. 씬의 노출 배율은 HDR 합성 단계에서 한 번 적용한다. 톤 매핑을 끄면 선형 값을 sRGB로 변환하여 출력한다. 예를 들어 노출 배율 1에서 선형 환경광 0.15는 8비트 캡처에서 약 108이다. 저수준 GpuDevice::DrawIndexed 호출과 2D는 별도 출력 경로를 사용한다.

`Material3D::emissive`는 조명이 꺼져도 표면에서 나오는 선형 HDR RGB 복사휘도를 지정한다. 선택한 `emissiveTexture`의 sRGB 색을 선형으로 변환해 이 값과 곱한다. 예를 들어 `{4, 1, 0.15}`인 램프는 노출과 톤 매핑 전에 밝은 주황색을 내며 블룸 임계값을 넘는 영역이 번진다. 정적 glTF의 `emissiveFactor`, `emissiveTexture`, `KHR_materials_emissive_strength`가 같은 렌더 경로를 사용한다.


기존 씬의 render3d.mode 값 0은 열 때 PBR로 변환되고 다음 저장에서 1을 기록한다. 씬에 저장된 노출, 환경광, 스카이박스와 그림자 설정은 유지한다. 재질과 조명에 따라 기존 이미지의 밝기와 색이 달라질 수 있다.

| 모드 | 깊이와 합성 |
| --- | --- |
| `MaterialAlphaMode::Opaque` | 텍스처와 기본색의 알파를 불투명으로 처리하고 깊이를 기록한다. |
| `MaterialAlphaMode::Mask` | 텍스처 알파와 기본색 알파의 곱이 `alphaCutoff`보다 작으면 픽셀을 버린다. 통과한 픽셀은 불투명하게 그리고 깊이를 기록한다. 그림자 패스에도 같은 컷오프를 사용한다. |
| `MaterialAlphaMode::Blend` | 불투명·컷아웃 뒤에 그리고 깊이는 검사하되 기록하지 않는다. 알파를 사용해 합성하며 방향광 그림자 패스에서는 제외한다. |

`doubleSided`를 끄면 뒷면을 컬링한다. 양면 표시에서는 렌더러가 뒷면의 저작 법선을 반전한다. 음수 스케일과 메시의 면 방향은 표시 결과에 영향을 준다.

새 필드가 없는 씬과 기본 `Material3D`는 `Mask`, 컷오프 `0.001`, 양면 표시를 사용한다. 이는 기존 불투명 재질과 알파 0/1 컷아웃 텍스처의 표시를 유지하기 위한 기본값이다. 완전히 불투명한 표면은 `Opaque`를 명시한다. 구형 씬 파일을 읽는 경로는 유지하며 새 저장에는 추가 필드를 기록한다.

기존 렌더러는 부분 알파를 깊이에 기록하면서 RGB를 블렌딩하지 않았고, Qt 합성에서만 알파가 적용되는 불일치가 있었다. **기존 부분 알파 텍스처·기본색을 반투명으로 사용하려면 `Blend`를 명시해야 한다.** 이를 모든 기존 씬에 자동 적용하면 가림과 그리기 순서까지 바뀌므로 완전한 외관 호환을 보장하는 자동 변환은 수행하지 않는다.

새 렌더링의 투명한 프레임 버퍼 읽기는 premultiplied RGB를 포함한다. Qt 3D 뷰포트는 이를 straight `Format_RGBA8888`로 변환한 뒤 반환하므로 이미지의 색 조회와 QPainter 합성에서 알파가 두 번 적용되지 않는다. 낮은 수준의 런타임 캡처와 비교할 때는 같은 알파 표현으로 해석해야 한다.

반투명 오브젝트는 카메라에서 **모델 원점까지의 거리**를 기준으로 먼 것부터 정렬한다. 같은 거리는 제출 순서를 유지한다. 교차하는 반투명 메시, 하나의 메시 내부에서 겹치는 삼각형과 큰 메시의 일부가 앞뒤로 교차하는 경우는 정확한 정렬을 보장하지 않는다. 반투명 모드는 물 전용 반사·굴절·수심 처리를 제공하지 않는다.

## PBR 텍스처 슬롯

| 필드 | 색 공간·채널 | 적용 |
| --- | --- | --- |
| `baseColorTexture` | sRGB RGB, 선형 알파 | `albedoColor`와 곱한다. |
| `normalTexture` | 선형 RGB | 접선 공간의 +Y 노멀 맵. `normalScale`이 XY 강도를 조절한다. |
| `metallicTexture` | 선형 R | `metallic` 상수와 곱한다. |
| `roughnessTexture` | 선형 R | `roughness` 상수와 곱하고 셰이더의 유효 거칠기 범위로 제한한다. |
| `occlusionTexture` | 선형 R | 환경광에 적용한다. `occlusionStrength` 0은 효과 없음, 1은 맵 값 전체 적용이다. 직접광에는 곱하지 않는다. |

값이 없는 슬롯은 기존 상수 기반 렌더링을 유지한다. 슬롯은 각각 독립 이미지이며 glTF ORM처럼 여러 값을 묶은 텍스처의 채널을 자동으로 해석하지 않는다. PNG, JPEG, BMP, TGA 등 기존 기본색 이미지 로더가 허용하는 파일을 사용한다.

재질 이미지는 축당 최대 8192픽셀과 디코딩 후 RGBA8 256 MiB까지 허용한다. 파일 크기 한도는 JPEG 128 MiB, 그 외 형식 64 MiB다. 8K RGBA8 이미지 한 장의 전체 밉 체인은 약 341 MiB이며, 같은 렌더러 컨텍스트의 경로 기반 재질 텍스처 캐시는 512 MiB를 사용한다.

한 장면에서 요청한 재질이 512 MiB를 넘으면 렌더러는 비동기로 준비하는 밉 체인 중 용량이 가장 큰 것부터 한 단계씩 낮춘다. 같은 텍스처와 샘플링 설정은 한 번만 계산한다. 다음 장면에서 여유가 생기면 줄였던 밉을 다시 올린다. 전환 중에는 직전에 업로드한 정상 텍스처를 유지한다. 밉을 줄일 수 없는 재질만으로도 한도를 넘으면 자산 오류를 보고한다.

노멀 맵은 정점의 법선과 화면 공간 위치·UV 미분으로 접선 프레임을 계산한다. 별도의 정점 접선 속성을 요구하지 않는다. UV나 접선이 퇴화한 픽셀은 메시 법선을 유지한다. UV가 없는 파일 모델에 텍스처를 요구하면 기존 자산 오류 경로를 사용하며, 실패한 재가져오기로 정상 캐시를 교체하지 않는다. 불러오지 못한 개별 텍스처는 오류 패널에 원인을 전달하고 이전에 정상으로 올린 버전이 있으면 유지한다.

```cpp
LuxEngine::Material3D material;
material.alphaMode = LuxEngine::MaterialAlphaMode::Opaque;
material.albedoColor = {.8f, .8f, .8f, 1.f};
material.baseColorTexture = "Assets/stone-color.png";
material.normalTexture = "Assets/stone-normal.png";
material.normalScale = 1.f;
material.metallic = 1.f;
material.metallicTexture = "Assets/stone-metallic.png";
material.roughness = 1.f;
material.roughnessTexture = "Assets/stone-roughness.png";
material.occlusionTexture = "Assets/stone-ao.png";
material.occlusionStrength = 1.f;
```

상수가 맵과 곱해지므로 금속성 맵을 그대로 사용하려면 `metallic = 1`로 설정한다. `metallic = 0`이면 맵이 있어도 비금속이다.

## 지형 레이어와 시차 폐색 매핑

불투명 메시의 `Material3D::heightTexture`에는 흰색이 가장 높은 선형 높이 맵을 넣는다. `parallaxDepth`는 메시 표면 아래로 표현할 최대 깊이(0~1m)다. 에디터의 **높이 텍스처**와 **시차 깊이 (m)**에서 조정할 수 있다. 비스듬한 시선일수록 더 많은 깊이 구간을 추적하며, 만난 UV에서 재질 맵들을 함께 읽는다. 충돌과 실루엣은 원래 메시를 따른다.

커스텀 메시에서 `Material3D::terrainLayer`에 보조 색상·노멀·거칠기·높이 맵을 지정하면 정점 알파가 두 지표면의 혼합 비율을 정한다. `heightBlend`(0~1)는 경계에서 더 높은 재질이 드러나는 정도다. 정점 알파 0과 1은 각각 원래 기본 재질과 보조 재질을 유지한다. Frontier County는 자갈과 풀의 실측 변위 맵, 3.5cm 시차 깊이를 사용한다.

## 밉맵과 샘플링

3D 재질의 `textureSampling` 기본값은 밉맵 사용, `TextureAddressMode::Repeat`, 이방성 필터링 사용이다. Details에서 밉맵·Clamp/Repeat·이방성을 바꿀 수 있다. 이방성 설정은 최대 16배를 사용하며 Vulkan 장치가 이를 지원하지 않으면 일반 선형 필터링으로 동작한다. Clamp와 Repeat에 각각 일반 삼선형 및 이방성 샘플러를 사용한다. 명시적으로 전달한 Nearest 텍스처는 점 샘플링을 유지한다.

- **Clamp**는 이미지 경계의 텍셀을 늘려 샘플링한다.
- **Repeat**는 0~1 범위 밖의 UV를 반복한다.
- **밉맵**은 화면에서 작게 보이는 표면에 낮은 해상도의 레벨을 사용한다. 전체 체인은 마지막 1×1까지 만든다.
- **이방성**은 비스듬히 보이는 표면의 샘플링에 사용한다.

2D와 픽셀 아트의 기존 호출은 그대로 유지한다. `GpuTexture::Initialize`의 새 `TextureSampling` 인자를 생략하면 밉맵이 없는 기존 텍스처를 만들며, `TextureFilter::Nearest`도 유지한다. 3D의 주소 모드와 이방성은 재질의 그리기 설정이다.

```cpp
LuxEngine::TextureSampling sampling;
sampling.mipmaps = true;
sampling.addressMode = LuxEngine::TextureAddressMode::Repeat;
sampling.anisotropic = true;
material.textureSampling = sampling;
```

CPU에서 각 밉의 한 행씩을 선형 부동소수점 값으로 유지한다. 다음 레벨에는 면적 가중 평균을 전달하고, 업로드할 때만 8비트로 변환한다. 홀수 크기와 1×N·N×1도 마지막 텍셀까지 반영한다. 기본 sRGB 색은 알파를 곱해 평균한 뒤 피복률로 나누고 sRGB로 변환한다. `OpaqueColor`는 알파와 독립적으로 색을 평균한다. 알파 마스크의 첫 단계에서는 컷오프를 통과한 면적을 사용한다.

금속성·AO는 선형 데이터다. `PerceptualRoughness`는 GGX 기울기 분산에 대응하는 거칠기의 네제곱을 평균한 뒤 네제곱근을 취한다. 일반 노멀은 출력 시 정규화한다. 상쇄된 방향의 대체 노멀은 다음 레벨 평균에 섞이지 않는다. `NormalVariance`는 평균 방향 벡터의 길이를 알파에 저장하고, `NormalMean`은 평균 벡터와 원본 알파 평균을 유지한다. 노멀 맵의 sRGB 입력은 거부한다.

씬의 `mesh.sampling`에는 `normal_map`과 `mip_semantic`도 기록할 수 있다. 생략하면 각각 false와 Default다. 의미 값 0~4는 Default, NormalVariance, PerceptualRoughness, NormalMean, OpaqueColor 순서다. 기본값은 저장할 때 생략한다. 알 수 없는 값은 거부한다. 각 텍스처 용도에 따른 색 공간, 노멀, 알파 컷오프 조합 제한은 업로드할 때도 적용한다.

`BuildTextureMipChain`은 최대 8192×8192 입력과 256 MiB 이하의 전체 밉 데이터를 허용한다. 잘못된 입력이나 실패는 기존 출력 체인을 보존한다. 밉이 없는 GPU 텍스처는 기존 16384 축 크기 상한을 유지한다. 파일 이미지 로더의 기존 크기·파일 크기 제한도 적용된다.

## 캐시와 수명

2D 캐시가 파일 변경을 감지해도 디코딩과 GPU 업로드가 성공해야 공유 리비전을 갱신한다. 손상된 파일을 복구한 뒤 2D에서 다시 로드하면 같은 파일을 쓰는 3D 재질도 새 리비전을 확인한다.

한 씬의 요청이 예산을 넘으면 해상도를 줄일 수 없는 텍스처부터 공간을 배정하고 나머지 공간에 맞춰 대형 밉 체인을 줄인다. 최소 레벨도 들어가지 않으면 해당 요청을 보류하고 예산 오류를 표시한다. 이미 수락한 업로드는 계속 진행하며, 씬의 요청량이 줄면 보류한 텍스처도 다시 준비한다.

3D 텍스처 캐시는 경로뿐 아니라 색 공간·밉맵·주소 모드·이방성·노멀 데이터 여부로 구분한다. 같은 파일을 기본색과 데이터 맵에 동시에 써도 서로 다른 색 공간으로 처리된다. 캐시의 512 MiB 예산에는 전체 밉 체인과 기존 단일 레벨 1차원 텍스처의 패딩 바이트를 포함한다. 잘못된 파일의 재가져오기는 자산의 기존 리비전을 유지하고, GPU 업로드 실패는 기존 정상 GPU 텍스처를 유지한다. 같은 리비전의 업로드 실패를 매 프레임 반복하지 않으며 새로 재가져온 리비전에서 다시 시도한다.

헤더에서 1,048,576텍셀 이상으로 확인한 3D 재질 이미지는 백그라운드에서 디코딩과 밉 생성을 한다. 준비 중에는 처음 로드한 슬롯에 재질 기본값을 적용하고, 다시 로드하는 슬롯에는 이전 정상 텍스처를 표시한다. 렌더 스레드는 컨텍스트마다 한 GPU 프레임에 준비된 대형 맵 하나를 전체 해상도와 전체 밉 체인으로 올린다. 이를 기다리는 에디터 씬 뷰와 게임 뷰는 카메라와 시뮬레이션이 정지해도 갱신된다.

`GpuTexture::GetMipCount()`와 `GetStorageBytes()`로 업로드 레벨과 데이터 크기를 확인할 수 있다. `GpuDevice::GetMemoryStats().allocationBytes`에도 사용자 텍스처의 전체 밉 데이터가 포함된다. 이 값은 엔진이 추적하는 데이터 크기이며 드라이버별 힙 정렬·메타데이터까지 측정하는 값은 아니다. 실제 해제 대기 중인 자원은 GPU가 사용을 마칠 때까지 집계된다.

머티리얼이 한 번 그려지는 동안 필요한 다섯 텍스처를 유지해, 다른 맵을 로딩하며 캐시를 축출해도 현재 그리기의 핸들이 무효화되지 않는다. 셰이더의 텍스처 디스크립터는 프레임별로 분리하고 D3D12의 개수 한도를 넘지 않는 은행으로 나눈다. 샘플러는 씬 디스크립터에서 공유한다.

## 검증

- `Engine_texture_mips`: 홀수·1차원·1×1 크기, 전체 체인 크기, sRGB/선형 평균, 투명 가장자리, 노멀 정규화, 잘못된 입력과 실패 원자성.
- `Forge_material_textures`: 실제 GPU의 1×1·1×9·13×1·7×5 밉 업로드와 그리기, 금속성·거칠기·노멀·AO의 픽셀 반응, Clamp/Repeat 및 이방성 샘플링.
- `Forge_materials`: 불투명·컷아웃·반투명 재질, 삽입 순서와 깊이·알파 합성.

```sh
ctest --test-dir build -R 'Engine_texture_mips|Forge_materials|Forge_material_textures' --output-on-failure
```

GPU 검사는 실제 그래픽 장치와 표시 세션이 필요하다. 플랫폼별 빌드 및 실제 GPU 통과 여부는 해당 실행 결과로 확인한다. 이 문서의 기능 목록이 모든 장치에서 검증 완료됐다는 뜻은 아니다. 텍스처 아틀라스의 밉 경계 확장·알파 커버리지 보존, 압축 텍스처, 프리컴퓨트된 밉 가져오기와 패킹 채널 선택은 후속 범위다.

### 비에 젖는 재질과 수면 노멀

`Render3DSettings::surfaceWetness`는 장면의 물막 포화도(0~1), `Material3D::wettingResponse`는 해당 재질에서 비에 노출되는 비율(0~1)이다. 두 값의 곱과 표면 경사에 따라 다공성 비금속의 베이스 컬러가 어두워지고 거칠기와 미세 노멀의 기복이 줄어든다. 실내 표면에는 기본값 0을 유지한다. Frontier County는 강수량, 일조, 구름에 따라 물의 축적과 증발을 고정 시간 스텝으로 갱신한다.

`WaterMaterial3D::rippleStrength`(0~1)는 기하 파도 위의 잔물결을 제어한다. 약 0.1~2.8m 파장에 해당하는 여섯 방향의 수면 기울기를 반사·굴절에 사용한다. `windVelocity`가 방향별 세기를, `weatherTime`이 위상을 결정한다. 화면의 한 픽셀에서 분해할 수 없는 파장은 감쇠시키고 남은 기울기 분산은 반사 거칠기에 반영한다. 잔물결은 셰이딩에 적용되며 충돌 및 부력은 원래 수면의 파도를 따른다.


### 재질 텍스처의 밉 필터링

색상 밉은 sRGB를 선형으로 디코딩해 평균한 뒤 다시 인코딩한다. 법선 맵은 축소된 방향을 단위벡터로 저장한다. 불투명 재질에서는 평균 법선의 길이를 알파 채널에 함께 보존해 거칠기에 미세면 분산을 더한다. 물결·포말처럼 알파를 데이터로 사용하는 맵은 자체 채널을 유지한다. 거칠기 맵은 GGX의 지각적 거칠기 `r`를 `r⁴` 공간에서 평균하고 네제곱근을 취한다. 투명 마스크는 재질의 알파 임곗값에 따라 실제 피복률을 저장한다.

재질의 비등방 필터는 장치가 허용하는 범위에서 최대 16배를 사용한다. `Render3DSettings::textureLodBias`의 +1은 한 단계 거친 밉을 선택한다. DLSS로 확대할 때는 화면에 그리는 재질의 UV 미분에 내부 해상도와 출력 해상도의 비율을 축별로 곱한 뒤 이 바이어스를 적용한다. 같은 보정을 화면 깊이·색상·모션 패스의 알파 검사와 밉 디버그 뷰에 적용한다. 그림자 맵은 자체 해상도에서 샘플링하므로 화면 배율을 적용하지 않고 지정한 바이어스만 사용한다. DLAA와 네이티브 TAA에서는 화면 배율이 1이다.

### GPU 인스턴싱

`Material3D::gpuInstancing`을 켜고 같은 `Mesh3D`를 연속으로 제출하면 호환되는 배치들이 하나의 인덱스 인스턴스 드로우로 묶인다. 씬 파일에는 `gpu_instancing`을 저장하며 생략하면 기본값은 꺼짐이다. 직접 제출하는 움직이는 물체에는 프레임 사이에 유지되는 고유한 `motionInstance`를 지정한다.

```cpp
LuxEngine::Material3D material;
material.gpuInstancing = true;
material.alphaMode = LuxEngine::MaterialAlphaMode::Opaque;
for (size_t i = 0; i < transforms.size(); ++i) {
    material.motionInstance = i + 1;
    renderer.DrawMesh(mesh, transforms[i], material);
}
```

LuxEditor에서는 메시 렌더러의 **GPU 인스턴싱**을 켜고 **씬 설정 → 렌더링 → GPU 시야 선별**을 선택한다. 첫 설정만 켜면 CPU가 시야를 판정하고 호환되는 그리기를 묶는다. 두 번째 설정은 Direct3D 12의 첫 3D 장면에서 사용한다. 재질별 인스턴싱은 복사와 붙여넣기에서도 유지된다.

동일한 텍스처와 재질 설정을 사용하는 불투명 및 알파 마스크 메시에서 모델 변환, 색상, LOD 전환 비율, 마스크 시드와 모션 이력은 개별적으로 처리한다. 본체·그림자·모션 패스와 식생 상세도 진단에서 같은 인스턴스의 전환 비율을 읽는다. 반전 방향, 인덱스 버퍼, 모션 추적 여부나 재질 설정이 다르면 묶음을 나눈다. 혼합 투명도, 수면, 삼면 투영 및 스트리밍 정점은 기존 경로를 사용한다. 렌더링 순서를 유지하며 가상 그림자 페이지에서 제외된 배치를 건너뛴다. 광선 추적에는 여전히 개별 변환을 제공한다.

보통은 같은 정점 버퍼를 연속으로 제출해야 한다. GPU 스키닝도 한 번 갱신한 같은 `Mesh3D`를 여러 위치에 직접 그릴 수 있다. Direct3D 12에서는 동일 모델의 같은 하위 메시를 사용하는 엔티티에 `gpuSkinning`과 `gpuInstancing`을 모두 켜면 서로 다른 포즈도 묶을 수 있다. 원본 정점과 가중치, 인덱스는 공유하고 본 행렬과 현재·이전 위치는 인스턴스별로 유지한다. 한 장면 패스에서 최대 256개의 독립 스킨 출력을 연결한다. 초과분과 원본이 다른 메시는 기존 그리기 경로를 사용한다. 이 경로에서 시야 판정은 CPU가 담당한다.

`BeginScene` 전에 `Render3DSettings::gpuFrustumCulling`을 켜면 지원되는 장치에서 호환되는 두 개 이상의 인스턴스를 [GPU로 선별](TheForge.md#인스턴스-가시성-및-간접-그리기)한다. 씬 파일의 `settings.render3d.gpu_frustum_culling`은 선택 항목이며 기본값은 꺼짐이다. 화면 밖 물체가 많으면 CPU가 제출 초기에 제외하는 편이 유리할 수 있다. 같은 카메라 경로에서 두 설정을 비교한다. 이 옵션은 화면 크기 기반 LOD나 깊이 기반 가림 판정을 수행하지 않는다.

`Renderer3D::Statistics`는 논리적 메시 수를 유지한다. `GpuFrameStats`의 수치는 다음과 같이 구분한다.

| 필드 | 집계 범위 |
| --- | --- |
| `instancedDrawCalls`, `indirectDrawCalls` | 현재 프레임의 인스턴스 그리기 수와 그중 간접 그리기 수 |
| `instancedObjects` | 그림자·색상·모션 등 패스별 제출 수의 합. 간접 명령은 압축 전 후보 수로 집계 |
| `cullingCandidates` | 현재 프레임에서 GPU로 카메라 판정을 요청한 수. 패스 중복 제외 |
| `completedCullingCandidates`, `completedVisibleInstances` | 같은 슬롯에서 완료한 이전 프레임의 카메라 후보 수와 가시 수. 후보가 0이면 비교할 표본이 없음 |

### 화면 크기 기반 LOD

`SelectMeshLod(camera, center, diameter, viewportHeight, thresholds, fadeFraction)`는 시야각, 월드 좌표의 중심·지름과 출력 높이를 사용해 화면상 크기를 픽셀로 근사한다. 카메라 상대 위치는 배정밀도로 계산한다. 임계값은 큰 값부터 작은 값 순으로 전달한다. 예를 들어 `std::array{800., 90.}`은 세 단계를 만든다. 화면 가장자리나 카메라 뒤의 물체가 측면 거리 때문에 무조건 최고 정밀도를 고르지 않도록 시선 방향 깊이의 하한을 중심까지 거리의 절반으로 둔다.

반환한 `level`은 사용할 단계다. `blend`가 양수일 때 현재 단계와 다음 단계에 `lodTransition`을 각각 양수와 음수로 지정하면 같은 픽셀을 상보적으로 선택한다. 기본 전환 폭은 임계값 양쪽 10%이고, 0이면 즉시 전환한다. 잘못된 입력이나 서로 겹치는 전환 구간은 `std::nullopt`를 반환한다. CPU에서 선택하며 메시 수명과 제출 순서는 호출자가 관리한다.

### 식생 메시 준비

`<LuxEngine/Renderer/Renderer3D/Foliage.hpp>`의 `PrepareFoliageMesh(vertices, indices, sag)`는 모델을 읽은 뒤 배치별로 복제하거나 GPU에 올리기 전에 한 번 호출한다. 위치, 법선, UV, 정점 색과 바람 가중치가 모두 같은 정점만 합친다. 삼각형의 순서와 각 모서리의 속성을 유지한다. 인덱스가 범위를 벗어나거나 속성에 유한하지 않은 값이 있으면 입력을 바꾸지 않고 `false`를 반환한다.

기본값 `sag = 0`은 중복만 정리한다. 0보다 크고 0.125 이하인 값은 연결된 조각마다 UV의 V 양 끝을 고정하고 중간 정점을 로컬 Y축 아래로 내린다. 최대 처짐은 조각의 가장 긴 변을 XZ 평면에 투영한 길이를 기준으로 정한다. 양 끝 사이에 정점이 없거나 V가 일정한 조각은 휘지 않는다. 원본의 수관 법선은 유지한다. 서로 다른 UV 조각이 연결돼야 하는 메시, 스키닝이나 모프처럼 별도의 정점별 데이터에 의존하는 메시에는 이 전처리를 적용하지 않는다.

```cpp
#include <LuxEngine/Renderer/Renderer3D/Foliage.hpp>

bool UploadLeaves(LuxEngine::GpuDevice& gpu, LuxEngine::Mesh3D& mesh,
                  std::vector<LuxEngine::Vertex3D>& vertices,
                  std::vector<LuxEngine::uint32>& indices) {
    return LuxEngine::PrepareFoliageMesh(vertices, indices, .03) &&
           mesh.Upload(&gpu, vertices, indices);
}
```

`BuildFoliageCardLod`는 준비한 직사각형 UV 격자를 연결된 조각별로 네 모서리와 삼각형 두 개로 단순화한다. UV 사각형이나 감김 방향이 맞지 않는 입력은 실패할 수 있다. 임의의 3D 모델 단순화에는 사용하지 않는다.

`BuildFoliageNeedles`는 UV가 0~1에 있는 잎 메시와 RGBA8 색상 지도를 입력받는다. 삼각형 안의 표본이 알파 기준 이상인 곳에 접힌 두 면으로 이루어진 솔잎을 만든다. 길이와 폭은 모델의 로컬 단위이며 `FoliageNeedles`의 시드와 삼각형당 표본 수로 분포를 조절한다. 투명한 지도는 빈 결과를 반환한다. 잘못된 입력은 기존 출력 배열을 보존한다. 이 메시를 근거리에서 기존 잎에 겹쳐 제출하고 거리가 멀어지면 추가 메시만 먼저 사라지도록 할 수 있다.

### 잎과 작은 가지에 쌓인 눈

`SurfaceModel::Foliage`에서 `foliageSnow`를 0~1 사이로 지정한다. 0이면 기존 재질을 그대로 쓰고, 1에 가까울수록 위를 향하는 잎에 눈이 많이 쌓인다.

```cpp
LuxEngine::Material3D needles;
needles.alphaMode = LuxEngine::MaterialAlphaMode::Mask;
needles.alphaCutoff = .5f;
auto& leaves = needles.surface.emplace();
leaves.model = LuxEngine::SurfaceModel::Foliage;
leaves.transmission = .43f;
leaves.foliageSnow = .72f;
```

원본 알파로 잎의 윤곽과 틈을 먼저 결정한 뒤, 보이는 픽셀의 선형 기본색에 눈 색을 섞는다. 메시의 법선, 노멀 맵, 기본색 밝기와 물체 좌표에 따른 분포를 사용한다. 눈이 많이 덮일수록 미세 법선을 완화하고 거칠기를 0.88 쪽으로 조정하며 투과광을 줄인다. 정점 색에 눈을 위한 추가 배율을 넣으면 원래 색이 왜곡되므로 기본 정점 색을 유지한다. 이 효과는 표면의 음영을 바꾸며 메시 두께와 충돌 형상에는 영향을 주지 않는다.

씬 파일의 `principled_surface.foliage_snow` 값은 0일 때 생략한다. 필드가 없는 이전 파일은 0으로 읽는다. 범위 밖의 값과 다른 표면 모델에 지정한 0 이외의 값은 유효성 검사에서 거부한다.

### 표면별 BRDF와 캐릭터

`Material3D::surface`에 `PrincipledSurface`를 지정하면 비등방 GGX, Burley 확산, 투명 코팅의 강도와 거칠기, 굴절률, 반사 색상을 제어한다. 코팅 노멀과 디테일 컬러·노멀·거칠기 맵을 따로 지정할 수 있다. 컬러는 sRGB로 읽고 나머지는 선형 데이터로 읽는다. `Foliage` 모델은 두께와 광원의 입사 방향으로 역광 투과량을 계산한다. `Cloth`에는 직물의 시인(sheen), `Skin`에는 두 폭의 반사 로브, `Hair`에는 머리카락 방향의 반사 로브 두 개를 사용한다. `Cornea`는 굴절률과 두께에 따라 홍채 표본 위치를 이동한다. `Character`는 두께 맵의 녹색 채널로 피부와 직물의 기여도를 혼합한다. Frontier County의 사람 세 모델에는 원본 의상의 UV에 맞춰 만든 피부·직물 마스크가 포함되어 있다.

`Mesh3D::UploadSkinned`는 선형 스키닝용 정점·본 가중치를 GPU에 한 번 업로드한다. 렌더 프레임 안에서 `UpdateSkin`에 메시 공간 본 행렬과 현재 바운드를 전달하면 컴퓨트 패스가 위치, 노멀, 이전 위치를 갱신한다. 하나의 메시에는 최대 1,024개의 본을 지원한다. `DrawMeshAsset`은 `Material3D::gpuSkinning`을 켜고 CPU에서 평가한 포즈가 선형 팔레트와 일치하는 경우 이 경로를 선택한다. 대조와 바운드 계산에는 CPU 비용이 든다. 모프, 비선형 포즈, CPU 정점이 필요한 레이 추적 장면은 CPU 스키닝 경로를 사용한다.

Frontier County의 원거리 가문비는 근거리 FBX에서 세 방향으로 구운 색·피복률·노멀·전면 깊이 아틀라스를 사용한다. 전면 깊이에서 햇빛 방향으로 주변을 검사해 가지의 자체 가림을 근사한다. `Material3D::lodTransition`은 동일한 배치의 근거리·원거리 메시를 상보적인 피복률로 전환한다. `Render3DSettings::foliageInteractions`에 최대 두 접촉 영역을 주면 플레이어와 차량 근처의 잎이 바깥쪽으로 휘고 처진다.
