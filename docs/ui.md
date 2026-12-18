# UI와 입력

[목차](README.md) · [기본 키](../README.md#조작) · [성능 측정](performance.md)

## F1 — Scene studio

| 영역 | 조작 |
|---|---|
| View | 카메라·조명 프리셋·디버그 채널·노출 |
| Sun and sky | 방향광·하늘·그림자. 건물 램프가 있으면 밝기·색온도 |
| Rendering | IBL·하늘 차폐·노멀 맵·GTAO·FXAA·Bloom·반투명·식생 조명 |
| Global illumination | [Probe GI·반사·SSGI](plans/01-gi.md)와 강도 |
| Scene Objects | [Environment / Test Models의 그룹별 가시성·Polygon/Gaussian, Solo·Focus·Restore](plans/04-object-management.md) |
| Gaussian | 밀도 LOD, 반경, 커버리지 표시 |

UI가 사용하는 입력은 카메라에서 무시한다. F1로 패널을 열거나 창이 포커스를 잃으면 마우스 캡처를 해제한다. `--capture`는 패널이 닫힌 채로 시작하고, `--benchmark`는 일반 카메라 조작과 패널 전환도 막는다.

## F3 — Timing

FPS, 프레임 시간, GPU 구간 타임스탬프(지원 시), draw·삼각형·Splat 수, 메시·맵·타깃·총 할당량, 활성 광원 수, 광원 목록 초과 수와 업로드량을 표시한다.

## 시작 카메라와 애드온

`--camera NAME`은 본체의 perspective 카메라를 선택하고 `--speed N`은 월드 단위/초로 이동 속도를 지정한다. `--addon FILE`은 원래 좌표, `--addon-at X Y Z FILE`은 이동 좌표에 씬을 추가한다. `--addon-place X Y Z YAW SCALE FILE`은 경계의 바닥 중앙을 배치 기준으로 삼고 +Y축 회전(도)과 균일 스케일을 적용한다. `--cutout`은 바로 앞 애드온의 `BLEND` 재질을 알파 마스크(임계값 0.5)로 근사한다.
