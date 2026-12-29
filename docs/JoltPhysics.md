# Jolt 물리

엔진의 물리 백엔드를 Jolt Physics 5.6.0으로 통일했다. Box2D 의존성·씬 어댑터와 자체 적분/바닥 충돌 구현을 제거했다. 공개 `PhysicsWorld`는 프레임워크 앱에서도 사용할 수 있고, 씬은 같은 API를 사용하는 별도의 2D·3D 월드를 소유한다.

3D 월드는 쌓인 물체의 침하와 흔들림을 줄이기 위해 Jolt 속도 제약을 20회, 위치 제약을 3회 반복한다. 2D 월드는 기존 Jolt 기본값을 유지한다. 이 반복 횟수는 씬 고정 시간 간격이나 서브스텝 수와 독립적이다. 접촉이 많은 장면은 CPU 비용이 증가할 수 있다. `Engine_jolt_physics`는 상자 10개를 60Hz에서 600스텝 적층하고 마지막 300스텝의 높이 오차와 수직 속도를 검사한다.

## 설치와 구성

프로젝트 CMake는 다운로드하지 않는다. 공식 Jolt의 `Build/`를 별도 빌드·설치하고 `Jolt_DIR` 또는 `CMAKE_PREFIX_PATH`, `LUX_JOLT_ROOT`로 설치 위치를 지정한다. 사용자 로컬 `~/.local`도 탐색한다. 준비한 기준은 공식 리비전 `e77f175595e64cb44218cc9d9d56fc365ad0e36a`이다.

```sh
cmake -S JoltPhysics/Build -B jolt-debug -G Ninja \
  -DCMAKE_BUILD_TYPE=Debug -DCMAKE_DEBUG_POSTFIX=d \
  -DCMAKE_INSTALL_PREFIX="$HOME/.local" -DCMAKE_POSITION_INDEPENDENT_CODE=ON \
  -DTARGET_UNIT_TESTS=OFF -DTARGET_HELLO_WORLD=OFF -DTARGET_SAMPLES=OFF \
  -DTARGET_VIEWER=OFF -DTARGET_PERFORMANCE_TEST=OFF \
  -DDOUBLE_PRECISION=ON \
  -DJPH_USE_DX12=OFF -DJPH_USE_VK=OFF -DJPH_USE_MTL=OFF -DJPH_USE_CPU_COMPUTE=OFF \
  -DINTERPROCEDURAL_OPTIMIZATION=OFF -DOVERRIDE_CXX_FLAGS=OFF \
  -DCPP_RTTI_ENABLED=ON \
  -DDEBUG_RENDERER_IN_DEBUG_AND_RELEASE=OFF -DPROFILER_IN_DEBUG_AND_RELEASE=OFF
cmake --build jolt-debug --target install --parallel
```

Release도 별도 빌드 디렉터리에서 같은 prefix에 설치한다. Debug/Release 아카이브를 섞지 않는다. Windows는 `USE_STATIC_MSVC_RUNTIME_LIBRARY=OFF`로 엔진과 같은 동적 CRT를 사용한다. `tools/InstallDeps.ps1`과 `tools/ci/SetupUnixDependencies.sh`에 준비 절차를 반영했다. Jolt GPU 컴퓨트는 사용하지 않아 DXC가 필요하지 않다.

Unix CI는 Jolt의 `CPP_RTTI_ENABLED=ON`으로 빌드한다. UBSan의 가상 함수 검사는 Jolt 클래스의 C++ 타입 정보를 참조하므로, RTTI가 없는 기본 Jolt 아카이브와 결합하면 링크에 실패한다.

엔진의 Debug는 Jolt Debug, Release는 Jolt Release를 사용하며 두 구성을 서로 대체하지 않는다. RelWithDebInfo·MinSizeRel은 Release 계열로 매핑한다. 이 제한은 `Jolt::Jolt`에만 적용하고 Qt 도구·SDL·X11 등의 일반 가져온 타깃은 설치된 구성과 구성 없는 위치를 사용할 수 있다. Jolt 구성 매핑에 Debug와 Release를 동시에 넣으면 가져온 타깃의 조건부 `NDEBUG` 정의가 잘못 적용될 수 있어, Debug 엔진과 Jolt의 검증 코드·내부 구조가 달라진다. 필요한 구성의 라이브러리를 먼저 설치해야 한다.

## 씬과 프레임워크

`<LuxEngine/Physics/PhysicsWorld.hpp>`는 Jolt 타입을 노출하지 않는다. 바디 설명을 동기화한 뒤 고정 시간으로 `Step`하고 `GetState`로 결과를 읽는다. `Contacts`는 현재 접촉, `BeganContacts`는 접촉 시작 이벤트를 제공한다. 메시·렌더러·Qt에 의존하지 않는다.

- 3D 박스와 캡슐 사이의 충돌과 정적·동적·키네마틱·트리거 바디를 Jolt가 처리한다. 충돌체만 있는 엔티티는 정적 바디다.
- 2D는 Jolt의 XY 평면 자유도 제약을 사용한다. 2D 렌더 순서용 Z는 씬에 보존하며 물리적 깊이로 사용하지 않는다. Box2D와 수치적으로 같은 결과를 보장하지 않는다.
- 씬은 월드 좌표에서 시뮬레이션하고 계층의 부모부터 로컬 Transform으로 환산한다. 크기·충돌체·질량·트리거 변경과 엔티티 삭제는 네이티브 바디에 반영한다.
- 바닥은 사용자가 배치한 정적 충돌체다. Y=0에서 물체를 멈추는 숨겨진 바닥은 없다.
- `Scene::GetCollisionEvents2D/3D`로 접촉 시작 이벤트를 읽는다. 3D 이벤트에는 월드 접점과 법선이 포함된다.

`PhysicsEngine::Step2D/Step3D` 단일 바디 호환 함수는 제거했다. 기존 프레임워크 앱은 `Scene::OnUpdate` 또는 `PhysicsWorld`로 옮긴다. 기존 Rigidbody/BoxCollider 씬 필드는 유지한다. 월드 좌표는 `double`이며 Jolt의 double-precision 위치와 연결한다.

박스의 월드 축 크기는 `0.000001~10000`을 지원한다. 작은 크기는 변환 Scale로 줄여도 동일하게 시뮬레이션한다. 0 크기·비유한 값 등으로 바디를 제외하면 엔티티 ID와 지원 범위를 로그에 한 번 알리고, 같은 오류를 매 프레임 반복하지 않는다. `PhysicsWorld::GetLastError()`로 독립 월드의 동기화 오류를 읽을 수 있다.

## 게임 코드에서의 사용

`Scene::GetVelocity3D`, `SetVelocity3D`, `AddImpulse3D`, `IsGrounded3D`, `Raycast3D`는 엔진 타입만 노출한다. 속도·중심 충격량·레이 좌표는 월드 좌표이며, C++ Scene API와 C# `Entity`에서 사용할 수 있다. [C# 게임플레이 물리](CSharpScripting.md#3d-게임플레이-물리)

속도 설정과 중심 충격량은 Rigidbody3D 값에 반영되고 다음 고정 스텝에서 Jolt에 전달된다. 충격량의 속도 변화는 `impulse / mass`다. 정적 바디의 이동과 운동학 바디의 동적 충격량은 거절한다. 잘못된 값·삭제된 엔티티는 실패를 반환하고, 속도 조회 실패는 출력값을 비운다. 접지는 마지막으로 동기화한 물리 결과를 조회한다.

레이캐스트는 가장 가까운 충돌체를 반환하고 방향을 정규화한다. 최대거리는 양수이며 100000 이하의 월드 거리다. 기본적으로 트리거를 제외하고, 무시할 엔티티와 트리거 포함 여부를 지정할 수 있다. 형상 내부에서 시작하면 거리 0·시작점·반대 방향 법선을 반환한다. 미검출이나 잘못된 입력은 false와 비어 있는 결과를 반환한다. 질의는 마지막 동기화 상태를 사용하며, 엔티티 삭제는 즉시 질의 대상에서 제거한다.

```cpp
LuxEngine::RaycastHit3D hit;
if (scene.Raycast3D(origin, forward, 5.0f, hit, playerId)) {
    const auto target = hit.entityId;
}
if (scene.IsGrounded3D(playerId))
    scene.AddImpulse3D(playerId, {0, jumpImpulse, 0});
```

## 동기화와 진단

`PhysicsWorld::Step`은 Jolt에 전달할 때 0이나 비정규 `float`가 되는 극소 시간값도 거부한다. 유효한 스텝을 다시 전달하면 오류를 지우고 그 스텝만 진행한다.

`PhysicsWorld::GetLastError()`는 잘못된 바디의 엔티티 ID, 중복 ID, 월드 한도·할당 실패와 잘못된 시간·중력을 진단한다. 월드 한도는 16384개다. 한도를 넘는 강체 목록을 제출하면 기존 월드를 유지하고 새 목록 전체의 동기화를 거부한다. 씬은 이 월드의 스텝과 이전 접촉 재전달을 건너뛴다. 용량 안에서 전체 바디 목록을 교체할 때 사라진 바디를 먼저 해제해 용량을 확보한다. 중복 ID는 해당 바디 전체를 거절하고 나머지 정상 바디는 처리한다. 정적 바디는 속도 0으로 처리한다. 정적·이동 바디의 broadphase 계층을 분리하며 키네마틱 바디도 정적 트리거와 접촉할 수 있다.

씬 API의 속도 입력은 축별 절댓값을 100000으로 제한한다. Jolt의 합성 속도 한도는 200000이며 입력으로 허용된 대각선 속도를 수용한다. 속도 조회는 물리 계산 결과를 Jolt의 한도까지 반환한다.

Scene은 `GetLastPhysicsError2D/3D()`로 최근 물리 스텝의 진단을 제공한다. 잘못된 바디를 조용히 무시하는 대신 엔티티를 식별할 수 있으며, 에디터 실행은 물리 진단이 발생하면 로그와 함께 일시정지한다. 값을 고친 뒤 정상 스텝을 진행하면 진단을 해제하고 바디를 다시 생성할 수 있다.

비균일 스케일의 부모 아래 회전한 자식 등 3D 월드 변환에 전단이 생긴 박스는 근사 충돌체를 만들지 않고 진단한다. 퇴화한 축도 같은 방식으로 거절한다. 지원되는 TRS 변환으로 고치면 다음 스텝에서 충돌체와 질의를 복원한다.

충돌체의 크기 자체는 양수여야 한다. 음수 크기를 절댓값으로 숨기지 않고 2D·3D 모두 진단하며, 미러링을 위한 Transform의 음수 스케일은 계속 지원한다.

접촉 시작은 네이티브 바디 핸들 대신 엔티티 쌍과 트리거 종류로 구분한다. 겹쳐 있는 상태에서 질량·크기 변경으로 Jolt 바디를 다시 생성해도 트리거가 중복 시작되지 않는다. 실제로 벗어났다가 다시 들어오면 새 시작 이벤트가 발생한다. 동적 비트리거 바디는 기존 LinearCast CCD를 유지한다.

휴면 중 두 바디가 모두 비활성이고 Jolt에서 접촉을 다시 보내지 않으면 `Contacts()`에 마지막 접점과 법선을 유지한다. 유효하지 않은 시간 스텝에서는 접촉 목록을 비운다. 다음 정상 스텝에서 접촉이 이어지면 시작 이벤트를 중복 발행하지 않는다. 바디 제거 시 보관된 접점도 제거한다.

2D와 3D에서 비트리거 동적 바디가 한 스텝에 자체 내부 반지름 이상 이동하면 정적 트리거의 완전 통과도 검사한다. 스텝 시작 자세에서 실제 이동한 구간을 양방향으로 형상 캐스트하고, 양 끝에서 모두 떨어진 채 지나간 센서를 이동 순서로 `BeganContacts()`에 보낸다. 스텝 종료 시 겹치지 않으므로 이 통과는 `Contacts()`나 접지 상태에 남지 않는다. 동기화로 위치만 바꾼 경우는 제외한다. 움직이는 센서, 회전만으로 일어나는 통과, 스텝 내부의 굽은 경로는 이 보완 검사의 범위 밖이다. 정밀한 궤적이 필요하면 물리 서브스텝도 조정한다.

`Engine_physics_integration`은 질의·필터·실패 출력, 속도·충격량·접지, 2D/3D CCD와 키네마틱 트리거, 런타임 질량·형상 변경, 중복 ID·오류 복구, 최대 용량 교체·초과 처리를 검사한다.

### 3D 캡슐

`CapsuleCollider3DComponent::halfHeight`는 로컬 Y축 방향 원통부의 절반 길이다. 끝부분을 포함한 전체 높이는 `2 * (halfHeight + radius)`다. 캡슐은 균일한 월드 스케일을 사용하며, 월드 반지름과 원통부 절반 길이는 각각 `0.000001` 이상, 전체 높이는 `10000` 이하다. 로컬 오프셋·트리거 설정과 기존 `Rigidbody3DComponent`를 함께 사용할 수 있다.

독립 `PhysicsWorld`에서는 `PhysicsBodyDescription::shape`를 `ColliderShape3D::Capsule`로 설정하고 월드 치수를 전달한다. 씬에서는 `CapsuleCollider3DComponent`를 추가한다. 3D 박스와 캡슐 중 하나를 엔티티에 지정한다. 씬과 프리팹은 캡슐을 `capsule_collider3d` JSON 컴포넌트로 저장한다.

### 3D 캐릭터 컨트롤러

`CharacterController3DComponent`는 캡슐 중심에 엔티티를 두고, Jolt의 가상 캐릭터로 바닥 접지, 벽을 따라 이동하는 동작, 경사 제한과 계단 오르기를 처리한다. 씬의 고정 물리 스텝에서 이동하며 반지름·원통부 반높이·최대 경사각·최대 계단 높이를 설정할 수 있다. 캐릭터 엔티티에는 컨트롤러를 단독으로 등록한다. 씬 파일 저장 전에 부모를 포함한 월드 스케일과 변환 후 캡슐 치수·계단 높이를 실행 시와 같은 조건으로 검사한다. 허용 범위를 벗어난 기존 씬은 열어서 수정할 수 있다. 저장이 거부되면 기존 파일과 메모리의 편집 값을 유지한다. C++ `Scene::IsGrounded3D`와 C# `Entity.IsGrounded3D`는 가상 캐릭터와 일반 강체의 마지막 물리 스텝 접지 상태를 같은 방식으로 조회한다.

`Scene::SetCharacterMotion3D`는 월드 XZ 이동 속도를 설정한다. 이동 의도는 새 값이 들어올 때까지 유지된다. 양수 점프 속도를 전달하면 다음 물리 스텝에서 접지 여부를 확인하고 한 번 적용한다. `Scene::GetCharacterState3D`는 최근 물리 스텝의 위치·속도·접지 여부와 바닥 법선을 반환한다. `SampleCargoYard`에서 WASD·방향키로 이동하고 Space로 점프할 수 있다.

Transform으로 구동하는 키네마틱 발판 위에서는 캐릭터가 발판의 이동을 따라간다. 캐릭터가 같은 발판의 자식이면 계층에서 반영한 이동을 한 번 적용하며, 공중에서는 부모 이동을 반영하면서 점프의 수직 속도를 유지한다. 캐릭터의 로컬 위치를 직접 변경하면 기존 수직 속도를 초기화한다.

캐릭터와 발판이 공통 그룹의 이동을 상속하는 경우, 공유 이동을 한 번 적용한다. 물리 바디가 없는 그룹 계층이 Transform으로 이동하거나 회전하는 동안 발판도 로컬에서 움직이면, 발판의 로컬 이동과 회전을 서브스텝마다 계산해 접지한 캐릭터에 적용한다. 점프 후에는 그룹의 Transform과 캐릭터의 수직 관성을 유지한다.

캐릭터는 물리 월드의 강체와 충돌한다. `CharacterController3DComponent::collideWithCharacters`를 양쪽 모두 켜면 서로의 이동을 막는다. 기존 씬에서 이 옵션의 기본값은 꺼짐이다. 씬 파일에서는 `character_controller3d.collide_with_characters`로 저장한다. 씬은 각 물리 서브스텝에서 캐릭터들의 월드 위치와 캡슐을 먼저 동기화한 뒤 엔티티 순서로 이동을 처리한다. 독립 `PhysicsWorld`에서는 호출자가 `MoveCharacter`로 등록한 캐릭터가 질의에 참여하며, 제거할 때 `RemoveCharacter`를 사용한다.

### 3D 대상 선택과 범위 검색

`Scene::Raycast3D`는 기본적으로 강체와 가상 캐릭터를 함께 검색한다. `PhysicsQueryTargets::Bodies`는 지형과 일반 충돌체, `PhysicsQueryTargets::Characters`는 캐릭터 캡슐만 검색한다. 캐릭터끼리의 이동 차단을 꺼도 검색할 수 있다. 카메라와 지면 검사에서 이전 강체 전용 동작이 필요하면 `Bodies`를 지정한다. 캐릭터 캡슐은 Jolt의 캐릭터 패딩을 반영한 위치에서 검색되며 강체 수와 일반 강체 접촉 이벤트에 포함되지 않는다.

```cpp
std::vector<LuxEngine::uint32> nearby;
const auto area = LuxEngine::OverlapShape3D::Sphere(5.0);
if (scene.Overlap3D(center, area, nearby, playerId, false,
                    LuxEngine::PhysicsQueryTargets::Characters)) {
    for (const auto id : nearby)
        SelectCharacter(id);
}
```

`OverlapShape3D::Box(size, rotation)`의 크기는 각 축의 전체 길이이며, `Capsule(radius, halfHeight, rotation)`은 로컬 Y축 원통부의 반높이를 받는다. 회전은 Transform과 같은 라디안 단위다. 구 반지름과 박스 각 변은 0.000001~10000, 캡슐은 충돌체와 같은 치수 제한을 적용한다.

질의는 마지막 물리 스텝에서 겹치는 충돌체의 ID를 오름차순으로 한 번씩 반환한다. 정상 무검출은 true와 빈 벡터를 반환한다. 잘못된 입력은 false를 반환하고 기존 결과를 보존한다. 무시할 엔티티 ID의 기본값은 0이고 트리거는 기본 제외한다. `Characters` 필터는 지형을 무시하므로 가시성까지 필요하면 전체 대상에 대해 가장 가까운 레이 결과를 확인한다.

### 정적 삼각형 메시 충돌체

`PhysicsWorld::PrepareTriangleMeshes(bodies, workers)`는 구역 전환 전에 3D 정적 메시의 Jolt 형상을 준비한다. 트리거와 다른 형상은 받지 않는다. 월드와 동시에 다른 작업을 실행하지 않는 시점에 호출한다. 호출한 스레드를 포함해 최대 8개 스레드를 사용한다. 모델의 공유 메시 주소와 축별 스케일이 모두 일치하면 한 형상을 사용한다. 메시 데이터는 공유하는 동안 변경하지 않고, 편집할 때는 새 데이터로 교체한다.

완료되면 준비 목록 전체를 교체한다. 실패하면 기존 목록과 활성 바디가 유지된다. 목록에 없는 바디는 기존처럼 동기화할 때 생성한다. `PreparedTriangleMeshCount()`로 고유 형상 수를 확인하고 `PrepareTriangleMeshes({})`로 준비 목록의 참조만 해제한다. 활성 바디의 참조는 남는다. 구역을 넓게 준비할수록 메모리 사용량이 커질 수 있다.

`TriangleMeshCollider3DComponent`는 로컬 정점과 삼각형 인덱스를 담은 `TriangleMeshCollider3DData`를 공유한다. 정점은 65,536개, 인덱스는 393,216개까지 허용한다. 씬 계층의 월드 변환을 사용하고, 음수 스케일로 반전되는 경우 삼각형 순서를 보정한다. 씬 JSON의 `triangle_mesh_collider3d`에 정점과 인덱스를 저장한다.

지형처럼 정적인 3D 표면에 사용한다. 3D 강체를 함께 지정할 때는 `BodyType::Static`을 사용한다. 같은 정점·인덱스의 공유 객체로 유지되는 바디는 형상을 재사용한다. 지형 청크를 제거하면 해당 충돌체는 즉시 레이캐스트에서 사라진다.

씬 설정에서 물리 작업 스레드는 0부터 8까지 지정할 수 있다. 0은 기존 단일 스레드 동작이다. 정지한 강체 휴면도 씬에서 명시적으로 활성화할 수 있다. 장애물 추가·이동·삭제나 중력 변경 시 휴면에서 깨어나도록 처리한다. 구 충돌체, 조인트와 전체 충돌 레이어·마스크는 후속 범위다.

## 64비트 위치 설정

Jolt는 `-DDOUBLE_PRECISION=ON`으로 빌드해야 한다. 새 설정은 `tools/ci/SetupUnixDependencies.sh`와 `tools/InstallDeps.ps1`에 포함했다. 기존 single-precision 설치와 ABI가 다르므로 재빌드하고 `Jolt_DIR` 또는 `LUX_JOLT_ROOT`를 지정한다. CMake는 라이브러리를 다운로드하지 않는다. 자세한 좌표·전송 경계는 [WorldCoordinates.md](WorldCoordinates.md)를 참조한다.
