# 렌더링 구조와 패스

[목차](../README.md) · [재질](materials.md) · [조명](lighting.md)

[씬 로더](../../src/scene.cpp)는 glTF의 메시·재질·광원과 레이어를 CPU 데이터로 변환한다. [렌더러](../../src/renderer.cpp)는 Vulkan 1.4 Dynamic Rendering과 Synchronization2를 사용하는 정적 Forward 렌더러다.

## 프레임 흐름

```text
카메라·UI·가시성 갱신 → 광원 분류 및 업로드
  → 필요한 램프 그림자·하늘 차폐·방향광 그림자 갱신
  → 선택한 Gaussian의 전면 깊이·가중 합성 → 불투명·마스크 Polygon → 공통 반투명
  → Direct HDR + Indirect HDR + Normal + Diffuse + 깊이 → 선택적 SSGI → Resolve (간접광 GTAO·하늘 합성) → Bloom 5단계 축소(사용 시)
  → 최종 패스 (톤 매핑·FXAA·Bloom) → ImGui → 표시
```

메인 패스는 시야 절두체 밖의 draw를 제외한다. `BLEND`는 primitive 중심 거리로 정렬하고 깊이를 쓰지 않으며 그림자 패스에도 넣지 않는다. [LightGrid](../../src/lights.cpp)는 유한 범위 광원을 화면 48×27 타일과 깊이 48구간으로 나누고, 나머지는 전역 목록으로 유지한다.

## 리소스와 동기화

- Frame UBO는 [C++ 정의](../../src/frame.hpp)와 [GLSL std140 정의](../../shaders/frame.glsl)가 일치해야 한다. 광원과 클러스터 참조는 [공통 PBR](../../shaders/pbr.glsl)의 SSBO binding 10으로 전달한다. [Gaussian 패스](../plans/03-gaussian-rendering.md)와 Probe는 추가 binding 11·12를 사용한다.
- `direct`, `indirect`, `depth`는 [Resolve](../../shaders/resolve.frag)의 입력이고 `resolved`는 Bloom과 최종 패스의 입력이다. 이미지 쓰기→샘플링과 광원 버퍼 복사→읽기에 명시적 배리어를 둔다.
- 공통 버퍼와 타깃은 이전 프레임의 펜스 이후 재사용한다. 리사이즈 시 스왑체인과 화면 크기에 종속된 리소스·디스크립터를 갱신한다.
