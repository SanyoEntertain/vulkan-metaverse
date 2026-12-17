# PBR과 텍스처

[목차](../README.md) · [렌더링 구조](architecture.md) · [조명](lighting.md) · [메모리 예산](../performance.md)

## 개선 전 사용하지 않았던 데이터

Sponza 본체 glTF에는 재질 28개, 이미지 72장이 있다. 25개 재질에 Base Color 텍스처가 있고 각각 24개에 Normal과 Metallic-Roughness 텍스처가 있다. 405개 Primitive 모두 `TANGENT`를 제공한다. 새 에셋을 구하기보다 이 정보를 먼저 복원한다.

기존에는 Base Color와 UV 한 쌍만 사용했다. [구현 버전](../base-sponza.md)에서는 [씬 자료구조](../../src/scene.hpp)와 [로더](../../src/scene.cpp)가 맵별 UV와 Tangent를 다루며 [렌더러](../../src/renderer.cpp)는 용도별 색공간과 밉 체인을 사용한다.

## 1. 텍스처 기반부터 정비

| 용도 | 셰이더가 읽을 값 | GPU 압축 후보 |
|---|---|---|
| Base Color / Emissive | RGB는 sRGB 디코딩, 알파는 선형 | BC7 sRGB |
| Normal | 선형 벡터 데이터, 세기 적용 후 정규화 | BC5, Z 복원 |
| Metallic-Roughness | 선형, 원본 G = Roughness, B = Metallic | BC7 또는 두 채널로 재배치한 BC5 |
| Occlusion | 선형, 원본 R 채널 | BC4 |
| HDR 환경맵 | 선형 HDR | BC6H |

- 원본 이미지가 여러 역할로 쓰일 수 있으므로 텍스처 캐시에서 색공간과 채널 재배치를 구분한다. 텍스처마다 UV 세트와 `KHR_texture_transform`이 다를 수 있다.
- 밉 체인과 삼선형 필터링을 지원한다. 장치 지원과 샘플러 설정에 맞춰 이방성 필터링 8×/16×를 비교한다. 색상은 선형 공간에서 축소하고 노멀은 재정규화한다.
- 사이프러스 잎은 작은 밉에서도 알파 테스트를 통과하는 면적이 급감하지 않도록 처리한다. 그림자 패스에도 같은 마스크 기준을 쓴다.
- GPU 압축과 KTX2 캐시는 선택형 전처리 경로다. 원본 PNG/JPEG 경로를 유지하고 압축 전에는 2K 제한으로 메모리 사용을 제어한다.

## 2. 표면 반사와 요철

1. 정점에 Tangent를 추가하고 월드 공간 TBN을 구성한다. `tangent.w`, 미러 변환, 양면 재질의 뒷면을 처리한다. Tangent가 없는 모델에 대한 생성 또는 대체 경로를 둔다.
2. glTF의 Base Color·Metallic·Roughness 계수와 텍스처를 함께 적용한다. 재질이 없는 경우와 `KHR_materials_unlit` 경로를 보존한다.
3. Cook–Torrance 모델에 GGX 분포, Smith 차폐, Schlick Fresnel을 사용해 확산광과 반사광의 에너지를 배분한다. [직사광과 IBL](lighting.md)을 분리해 검증한다.
4. Emissive Factor와 텍스처를 선형 HDR 색상에 더한다. 밝게 보이는 표면과 주변을 밝히는 실제 광원은 별개다. [촛불](../effects/candles.md)에서 이를 각각 검증한다.

## 3. Sponza 재질 마감

- **석재·바닥·금속 문:** 노멀과 거칠기의 차이가 비스듬한 빛과 반사에서 드러나는지 확인한다.
- **아이비·사이프러스:** 양면 조명과 얇은 잎의 역광 투과를 비교한다. 커튼은 기본 PBR 이후 직물 광택을 검토한다.
- **Dirt Decal:** 기존에는 `BLEND`라서 빠지던 `dirt_decal`을 실제 알파 합성으로 복원했다. 나뭇잎용 `--cutout`을 일괄 적용하지 않는다.
- **유리:** 본체 `glass`는 이름과 달리 원본에서 불투명 재질이다. 투명 유리 근사는 원본 해석이 아닌 프리셋 옵션으로 구분한다.

검증 화면에는 Base Color, 월드 노멀, Roughness, Metallic, Emissive를 각각 표시한다. 조명 효과를 끈 상태에서도 맵과 UV, 채널, 뒷면 방향 오류를 찾을 수 있어야 한다.
