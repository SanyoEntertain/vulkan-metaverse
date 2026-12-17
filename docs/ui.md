# UI와 재생 규칙

[목차](README.md) · [로드맵](roadmap.md) · [성능 패널](performance.md)

[Dear ImGui](https://github.com/ocornut/imgui)의 SDL3·Vulkan 백엔드를 사용한다. 현재 [기본 씬 패널](../src/ui.cpp)은 카메라·조명·렌더링·애드온·성능만 제공한다. 아래 Effects 영역은 **두 번째 목표의 설계안**이다. 오른쪽 접이식 패널에 구현된 기능부터 추가한다. UI는 [톤 매핑 이후](rendering/architecture.md)에 표시한다.

## 초기 화면 예시

```text
Scene       Camera [PhysCamera001 ▾]    Preset [Daylight ▾]
            [✓] Curtains   [✓] Ivy   [✓] Trees

Effects     [✓] Hide Candles

Flood       [Play] [Pause] [Stop] [Restart]
            ├──────────────┤  Stopped / 180    [1× ▾] [ ] Loop
Explosion   [Play] [Pause] [Stop] [Restart]
            ├──────────────┤  Stopped / 100    [1× ▾] [ ] Loop
            [Reset Effects]

Lighting    Sun / Sky / Exposure / Lamps
Rendering   Quality / Shadows / AO / IBL / Bloom / AA / Tone Mapping
Performance FPS / GPU ms / VRAM / Active Lights / Triangles
```

## 표시와 재생 상태

**[촛불](effects/candles.md)은 체크하면 숨긴다.** 기본값은 `[✓] Hide Candles`다. 체크를 해제하면 메시·불꽃·점광원이 함께 나타나고, 다시 체크하면 조명 및 그림자 관련 작업까지 제외한다. `Show Candles`처럼 반대 의미의 라벨을 섞지 않는다.

[Flood](effects/flood.md)와 [Explosion](effects/explosion.md)은 각각 독립적인 시간과 상태를 갖는다. 한 쪽의 일시정지나 탐색이 다른 쪽의 재생 위치를 바꾸지 않는다.

| 조작 | 동작 |
|---|---|
| Play | 정지 상태에서는 첫 샘플부터, 일시정지 상태에서는 현재 위치부터 재생 |
| Pause | 현재 프레임과 그에 연동된 조명을 유지하고 시간 진행을 멈춤 |
| Stop | 효과와 관련 광원을 숨기고 재생 위치를 처음으로 초기화 |
| Restart | 첫 샘플로 돌아가 바로 재생 |
| Timeline | 지정한 샘플을 표시. 정지 상태에서 탐색하면 일시정지 미리보기로 전환 |
| Speed / Loop | 0.25×·0.5×·1×·2×, 반복 여부를 효과별로 지정 |
| 재생 종료 | 반복이면 처음으로, 아니면 Stop과 같은 상태로 전환 |
| Reset Effects | 촛불 숨김 + 두 효과 Stop. 카메라와 기본 조명은 유지 |

## 로딩과 시간

- 처음 표시할 때 비동기로 준비하고 `Loading…`을 표시한다. 실패 시 원인과 재시도를 해당 효과에만 표시한다. 기본 씬과 카메라는 계속 동작해야 한다.
- 로딩 중 숨기기·정지·탐색이 들어오면 이전 요청의 완료 결과가 새 상태를 덮어쓰지 않도록 한다. 데이터 준비가 끝나기 전에 재생 시간이 흘러가지 않게 한다.
- 재생 시간은 렌더링 프레임 수가 아니라 실제 경과 시간과 효과별 재생률을 기준으로 한다. [메인 루프](../src/main.cpp)의 이동용 50ms 제한은 애니메이션 시계에 그대로 적용하지 않는다.
- 두 효과의 동시 재생은 [깊이 합성](rendering/architecture.md)과 메모리 검증 뒤 활성화한다. 그전에는 동시 재생 제한을 UI에 표시한다.

## 입력 우선순위

| 입력 | 계획 |
|---|---|
| `F1` / `F3` | 전체 UI / 성능 패널 표시 전환 |
| `Esc` | 카메라 마우스 캡처 해제 |
| UI 밖 왼쪽 클릭 | 카메라 조작 시작 |
| UI 클릭·드래그·텍스트 입력 | ImGui가 사용하는 입력은 카메라에서 무시 |
| `WASD`, `Q/E`, `Shift`, `R` | 기존 이동·가속·카메라 초기화 유지 |

SDL 이벤트를 먼저 UI에 전달하고, 마우스·키보드 캡처 여부를 각각 확인한다. 이벤트 처리뿐 아니라 매 프레임 키 상태를 조회하는 이동 처리에도 같은 규칙을 적용한다.
