# 03 · Vulkan 혼합 렌더링

[통합 작업](README.md) · [변환](02-gaussian-conversion.md)

## 패스 순서

1. `src/renderer.cpp`에서 기존 광원과 Shadow Proxy를 준비한다. Gaussian도 태양·램프·하늘 차폐용 원본 Polygon을 유지한다. 숨기면 프록시도 제외한다.
2. `splat.vert`에서 인스턴스당 정점 4개로 월드 접평면 Quad를 투영한다. `splat-depth.frag`은 타원과 원본 면의 교집합에 알파 마스크를 적용하고 가장 가까운 깊이를 기록한다.
3. `splat.frag`은 앞쪽 깊이 허용 범위에 있는 샘플만 `exp(-4.5 r²)`로 가중한다. RGBA16F 4개에 Direct·Indirect·Normal·Diffuse를 가산한다. `normalize.frag`이 누적 가중치로 나눠 메인 타깃에 기록한다. 누적 타깃은 첫 전환 시 할당한다.
4. 같은 Depth에 불투명 Polygon을 렌더링한다. 더 가까운 면만 결과를 덮어쓴다. BLEND는 두 표현의 Primitive 중심을 함께 정렬하고 깊이 쓰기 없이 합성한다. Gaussian BLEND는 타원의 중첩으로 불투명도가 증가하지 않도록 셀 경계에서 잘라 재질 Alpha를 적용한다.
5. `shaders/pbr.glsl`은 두 방식의 GGX·재질·LightGrid·그림자·Probe를 공유한다. SSGI → Resolve/GTAO → Bloom → 톤 매핑·FXAA → UI는 공통이다.

## 리소스·검증

Frame UBO와 `shaders/frame.glsl`은 같은 레이아웃이다. binding 10은 LightGrid, 11은 Probe SSBO, 12는 Gaussian 전면 깊이, 13은 Gaussian의 정점 속성 복원용 원본 정점 버퍼 범위다. 깊이 쓰기→샘플링→다시 깊이 테스트 순서에 명시적 배리어를 둔다. 리사이즈 시 화면 타깃과 이력을 재생성한다.

```sh
VK_LAYER_VALIDATE_SYNC=1 ./build/gltf_viewer tests/fixtures/pbr.gltf \
  --addon tests/fixtures/cutout-addon.gltf --model sample Sample --gaussian sample --ssgi --frames 6
```

Splat coverage와 Depth·Normals·Metallic·Roughness 채널로 경계·가림·재질을 확인한다. 표면 Gaussian은 체적 3DGS가 아니며 실루엣, 얇은 잎, 교차 투명체와 고광택 근접 표면에서 차이가 날 수 있다. 자체 Gaussian 그림자 및 투명 픽셀 단위 정렬은 후속 과제다.
