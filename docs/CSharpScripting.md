# C# 스크립트 기반

게임 스크립트 언어를 C#으로 정하고 .NET 10을 호스팅하는 기반을 추가했다. 엔진의 Scene·ECS는 C++로 유지했다. C#은 ABI 테이블을 통해 엔티티 수명과 Transform을 조회·변경하며, Scene의 원시 포인터를 보관하지 않는다.

## 준비와 빌드

.NET 10 SDK와 네이티브 호스팅 팩(`nethost.h`, `hostfxr.h`, `coreclr_delegates.h`, nethost 라이브러리)을 준비한다. CMake는 `dotnet` 실행 파일의 설치 루트에서 호스팅 팩을 찾는다. Fedora처럼 배포판 RID를 사용하는 SDK도 `dotnet --info`의 RID를 읽어 탐색한다.

일반 설치를 찾지 못하면 `LUX_DOTNET_EXECUTABLE`, `LUX_DOTNET_RID`, `LUX_DOTNET_HOST_INCLUDE_DIR`, `LUX_NETHOST_LIBRARY`로 경로를 명시할 수 있다. CMake 구성과 스크립트 빌드는 NuGet 패키지를 다운로드하지 않도록 했다.

빌드 결과는 실행 파일 옆의 `managed/`와 플랫폼별 nethost 라이브러리로 배치한다. 실행할 컴퓨터에는 호환되는 .NET 10 런타임도 필요하다. 런타임 설치 루트가 표준 경로와 다르면 `ScriptRuntimeConfig::dotnetRoot`를 지정할 수 있다.

## 스크립트 작성

```csharp
using LuxEngine;

namespace Game {
    public sealed class Mover : EntityScript {
        protected override void OnUpdate(double deltaTime) {
            Transform value = Entity.Transform;
            value.Position.X += deltaTime;
            Entity.Transform = value;
        }
    }
}
```

기존 객체를 모두 지운 씬에 숫자 ID를 보존해 가져오면 이전 스크립트의 엔티티 접근이 차단된다. 다음 인스턴스 준비에서 같은 어셈블리 경로로 새 스크립트 세계를 초기화한다. 일반적인 영역 스트리밍에서는 다른 영역의 스크립트 인스턴스와 필드를 유지한다.

`Entity`는 세계 ID와 엔티티 ID를 보관한 불변 참조 객체다. `Transform`은 값 스냅샷이므로 읽은 값을 편집한 뒤 다시 대입한다. `OnCreate`, `OnUpdate`, `OnDestroy`는 씬 소유 스레드에서 호출한다. `Entity.IsValid`는 엔티티 삭제와 씬 수명 종료를 반영한다.

스크립트 프로젝트는 `net10.0`을 대상으로 하고 `LuxEngine.ScriptCore.dll`을 참조한다. 생성 게임 템플릿은 `Scripts/GameScripts.csproj`, `Scripts/Mover.cs`, 오프라인 NuGet 설정과 `.editorconfig`를 제공한다. 사용자 코어 DLL을 게임 출력으로 중복 복사하지 않도록 참조의 `Private` 값을 `false`로 둔다.

C#도 C++과 같이 여는 중괄호를 같은 줄에 두고 함수 사이에는 빈 줄을 둔다. 저장소와 생성 프로젝트의 `.editorconfig`에 규칙을 기록했다.

## C++ 프레임워크 연결

```cpp
#include <LuxEngine/Scene/Entity.hpp>
#include <LuxEngine/Scripting/ScriptRuntime.hpp>

LuxEngine::ScriptRuntime scripts;
LuxEngine::ScriptRuntimeConfig config;
config.assemblyPath = "Content/Scripts/GameScripts.dll";

auto entity = scene.CreateEntity("플레이어");
entity.AddComponent<LuxEngine::ScriptComponent>() = {"Game.Mover", true};
if (!scripts.Initialize(scene, config))
    throw std::runtime_error(scripts.GetLastError());

// 애플리케이션의 업데이트 안에서, scene.OnUpdate 이전에 호출한다.
if (!scripts.Update(deltaTime))
    throw std::runtime_error(scripts.GetLastError());

// 씬 파괴 또는 교체 전에 종료한다.
scripts.Shutdown();
```

`ScriptComponent`의 클래스 이름과 활성 상태는 씬 JSON과 계층 복제에 포함한다. `ScenePlayer`는 `--scripts 어셈블리경로`를 지원하며, 생략하면 실행 폴더의 `Content/Scripts/GameScripts.dll`을 사용한다. 스크립트가 붙은 플레이어에는 기존 내장 WASD 동작을 중복 적용하지 않는다.

## 수명과 오류 처리

각 런타임 세계는 별도 collectible `AssemblyLoadContext`를 사용한다. 스크립트 클래스 변경·활성 상태 변경·엔티티 삭제는 다음 업데이트에서 반영한다. 게임 어셈블리 컨텍스트는 종료 시 해제 요청하고, 프로세스에 로드한 .NET 호스트는 프로세스 종료까지 유지한다.

C# 예외는 네이티브 ABI 경계를 넘어 전파하지 않고 오류 문자열로 반환한다. 잘못된 스레드에서 업데이트하거나 수명이 끝난 씬에 접근하면 요청을 거부한다. 관리 코드에서 임의의 백그라운드 스레드로 씬·입력 API를 호출하는 흐름은 지원하지 않는다.

현재 연결한 범위는 수명 콜백, 엔티티 유효성, 64비트 Transform, 키 입력 조회, Animator 제어·이벤트, 사용자 필드 Inspector 편집과 씬 직렬화다. 내장 소스 편집·명시적 빌드·진단 위치 이동은 [에디터 작업 공간](EditorWorkspace.md)에 정리했다. 언어 서버와 별도 게임 프로세스 중단점 디버거는 [스크립트 개발 도구](ScriptDevelopment.md)에 연결했다. 자동 컴파일·핫 리로드는 후속 개발 범위다. C++의 임의 ECS 컴포넌트와 템플릿 확장은 유지하고 필요한 구현만 `.inl`에 두었다.

## 3D 게임플레이 물리

`Entity.SetCharacterMotion3D`는 컨트롤러의 월드 XZ 이동 속도와 선택적인 점프 속도를 다음 물리 스텝에 전달한다. `TryGetCharacterState3D`로 마지막 물리 스텝의 위치·속도·바닥 법선·접지 여부를 읽을 수 있다. `Entity.IsGrounded3D`는 캐릭터 컨트롤러 또는 3D 강체의 접지 상태를 반환한다.

3D 강체에는 `TryGetVelocity3D`, `SetVelocity3D`, `AddImpulse3D`를 사용한다. `Entity.Raycast3D`는 같은 씬에서 호출 엔티티를 제외하고 가장 가까운 충돌체를 찾는다. 결과에는 엔티티 ID, 월드 접점·법선·거리가 포함된다. `includeTriggers`는 기본적으로 꺼져 있다.

```csharp
protected override void OnUpdate(double deltaTime) {
    double x = Input.IsKeyPressed(LuxKey.D) ? 2.5 : 0;
    double jump = Entity.IsGrounded3D && Input.IsKeyPressed(LuxKey.Space) ? 5 : 0;
    Entity.SetCharacterMotion3D(new Vector3d(x, 0, 0), jump);
}
```

### 캐릭터 선택과 다중 대상 검색

`Entity.Raycast3D`는 호출자를 제외하고 일반 충돌체와 캐릭터를 모두 검사한다. `PhysicsQueryTargets.Bodies`와 `PhysicsQueryTargets.Characters`로 검색 대상을 제한할 수 있다. 캐릭터 이동 차단은 씬의 `collide_with_characters` 옵션으로 설정한다.

```csharp
Span<uint> ids = stackalloc uint[16];
int count = Entity.OverlapSphere3D(center, 5, ids, targets: PhysicsQueryTargets.Characters);
if (count > ids.Length) {
    ids = new uint[count];
    count = Entity.OverlapSphere3D(center, 5, ids, targets: PhysicsQueryTargets.Characters);
}
if (count >= 0 && count <= ids.Length)
    foreach (uint id in ids[..count])
        SelectCharacter(id);
```

`OverlapSphere3D`, `OverlapBox3D`, `OverlapCapsule3D`는 호출자를 제외하고 겹치는 엔티티 ID를 오름차순으로 한 번씩 쓴다. 박스는 전체 크기, 캡슐은 반지름과 원통부의 반높이를 받는다. 박스와 캡슐의 회전은 월드 기준 라디안이다. `includeTriggers` 기본값은 false다. 반환값이 0이면 무검출, -1이면 잘못된 입력이나 사용할 수 없는 씬이다. 버퍼가 작으면 전체 개수를 반환하며, 이때와 오류 시에는 버퍼를 보존한다. `Span<uint>.Empty`로 필요한 크기를 먼저 조회할 수 있다.

## 회귀 테스트

`Engine_csharp`은 실제 .NET 호스팅으로 관리 스크립트를 실행한다. 생성·업데이트·종료 콜백, Transform 변경, 활성 상태 변경, 엔티티 삭제, 예외 격리, 재시작, 씬 수명 종료, 잘못된 스레드 호출, ScriptComponent 저장·로드를 검사한다. `CMake_dotnet_host_discovery`는 배포판 RID와 플랫폼별 호스팅 팩 후보의 선택을 검사한다.

## 사용자 필드와 Inspector

지원하는 필드 형식은 `bool`, `int`, `float`, `string`, `System.Numerics.Vector2/Vector3/Vector4`, `LuxEngine.Vector3d`, `Entity` 참조다. public 인스턴스 필드 또는 `[SerializeField]`가 붙은 비공개 필드를 노출하며 static·readonly 필드와 속성은 편집하지 않는다. 지원하지 않는 노출 필드 형식이나 같은 이름의 숨겨진 필드는 진단 오류를 반환한다.

```csharp
public sealed class Player : EntityScript {
    public float Speed = 4;
    public int Health = 100;
    public Entity? Target;
    [SerializeField] private System.Numerics.Vector3 spawnOffset;
}
```

1. Details의 C# Script에서 스크립트 컴포넌트를 추가하고 `Game.Player`처럼 전체 클래스 이름을 지정한다.
2. 게임 스크립트를 빌드한 다음 **어셈블리에서 필드 읽기**로 `GameScripts.dll`을 선택한다. 이 동작은 타입 생성자를 한 번 호출해 필드 기본값과 형식을 조회하며 `OnCreate`를 실행하지 않는다. 지원 형식이 같은 기존 값은 유지하고 새 필드는 기본값으로 추가한다.
3. 형식별 입력으로 값과 엔티티 참조를 편집한다. 편집은 씬 Undo/Redo, 저장·열기, 계층 복사·붙여넣기에 연결된다.
4. 독립 플레이어나 생성 게임에서 스크립트가 붙을 때 저장한 값을 먼저 적용하고 `OnCreate`를 호출한다.

씬 JSON의 `script.fields`는 필드 이름별 `{type, value}` 레코드를 저장한다. type 값은 bool=0, int=1, float=2, string=3, Vector2=4, Vector3=5, Vector4=6, Entity=7이다. 최대 128개 필드, 이름 256 UTF-8 바이트, 문자열 16 KiB, 전체 필드 데이터 64 KiB를 허용한다. 숫자는 유한값만 허용하고 형식이 바뀐 필드·알 수 없는 필드 이름은 런타임에서 오류를 반환한다.

엔티티 참조는 씬 내부 ID로 저장하고 현재 런타임 세계의 Entity 핸들로 복원한다. 계층 가져오기와 프리팹 인스턴싱에서는 대상 ID로 재매핑하며 가져오기 범위 밖 참조는 0으로 비운다. 씬 참조 원본 갱신에서도 내부 참조를 재매핑하고, ID 차이만으로 사용자 재정의로 판단하지 않는다. 삭제된 대상의 핸들은 `IsValid`가 false를 반환한다.

실행 중 C++에서 필드를 바꾸면 다음 업데이트에 기존 인스턴스에 변경분을 적용한다. 엔티티 참조는 현재 씬에서 다시 해석하며, 값이 같으면 직렬화를 생략한다. 관리 코드가 바꾼 런타임 값은 유지한다.

필드명을 바꿀 때 이전 이름을 `[FormerlySerializedAs("OldAmount")]`로 지정할 수 있다. 실행 시 이전 이름을 해석하며 에디터에서 **어셈블리에서 필드 읽기**를 수행하면 호환되는 값을 새 이름으로 옮긴다. 알 수 없는 필드가 있거나 이전 이름과 새 이름이 중복되거나 타입이 다르면 기존 값을 유지하고 적용을 중단한다. 기본값과 기존 값을 합친 결과도 저장 한도를 검사한다. 이름으로 연결된 애니메이션 트랙은 별도로 확인한다.

네이티브 엔진과 ScriptCore는 브리지 ABI 11로 함께 빌드하고 배포한다. 애니메이션 이벤트는 Animator와 클립 순서로 전달한다. 콜백에서 예외가 발생하면 호출을 시도한 이벤트까지 소비하고 아직 전달하지 않은 이벤트는 대기열에 남긴다. 각 레코드는 이름과 본문의 32비트 바이트 길이 두 개와 UTF-8 데이터로 구성된다. 종료 콜백 실패는 정리를 마친 뒤 `GetLastError()`로 조회한다. 게임 플레이어는 Update 예외를 해당 인스턴스에 격리하고 에디터 미리보기는 디버깅을 위해 일시정지한다.

`Engine_csharp`은 실제 호스팅으로 필드 reflection, private 속성, OnCreate 이전 적용, 엔티티 참조, 씬 저장/로드, 가져오기 ID 재매핑과 형식 불일치 거부를 검사한다. `Editor_script_fields`는 실제 Qt 입력으로 정수·실수·벡터·엔티티 참조 편집, Undo/Redo와 저장·다시 열기를 검사한다.

스크립트 작업 공간의 빌드는 `DOTNET_ROOT`에 `dotnet` 실행 파일이 있으면 해당 SDK를 사용하고, 그렇지 않으면 PATH의 `dotnet`을 사용한다. 워크스페이스에 설치한 포터블 SDK를 쓰려면 에디터 실행 전에 `DOTNET_ROOT`를 그 설치 경로로 지정한다.
