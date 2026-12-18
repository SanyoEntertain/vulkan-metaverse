# PBR과 텍스처

[목차](../README.md) · [렌더링 구조](architecture.md) · [메모리 실측](../performance.md)

[씬 로더](../../src/scene.cpp)는 glTF Metallic-Roughness 재질의 맵별 UV·변환·Tangent를 읽는다. [공통 셰이더](../../shaders/pbr.glsl)는 Polygon과 [Gaussian](../plans/02-gaussian-conversion.md)의 GGX PBR을 계산하며 Tangent가 없으면 화면 공간 미분으로 대체한다. 발광 재질은 주변을 밝히는 광원을 자동으로 만들지 않는다.

## 밉과 KTX2 캐시

| 맵 | 캐시 포맷 |
|---|---|
| Base Color / Emissive | BC7 sRGB |
| Normal | BC5 (셰이더에서 Z 복원) |
| Metallic-Roughness / Occlusion | BC7 UNORM |
| 알파 마스크의 Base Color | RGBA8 sRGB (무압축) |

밉을 만들 때 색상은 선형 공간에서 축소하고 노멀은 재정규화하며 마스크는 알파 테스트 면적을 보정한다. 장치와 샘플러가 지원할 때 이방성 필터링은 최대 8×다.

[변환 명령](../sponza.md#텍스처-캐시-준비-선택)은 원본 해상도부터 1×1까지 [프로젝트용 KTX2 캐시](../../src/texture_cache.cpp)를 생성한다. 일반 glTF는 변환한 씬·애드온과 같은 구성으로 `--asset-cache DIR`을 지정한다. 키는 원본 바이트·용도·알파 임계값·변환 버전을 반영한다. 실행 중에는 캐시를 쓰지 않고, 손상되거나 빠진 항목은 원본에서 읽는다. BC 미지원 GPU에서는 캐시 없이 씬을 다시 로드한다.

## 정점 레이아웃

모든 맵이 같은 UV를 사용하고 정점 색상·GPU 포맷 조건을 만족하면 [정점 패킹](../../src/vertices.cpp)으로 정점당 32바이트를 쓴다. 조건을 만족하지 못하면 씬 전체가 96바이트 레이아웃을 사용한다.
