# GI · PBR Surface Gaussian 통합 작업

[문서 목차](../README.md) · [조명](01-gi.md) · [변환](02-gaussian-conversion.md) · [렌더링](03-gaussian-rendering.md) · [모델 그룹](04-object-management.md) · [측정](05-benchmark.md)

기준은 Vulkan Forward Polygon 경로다. 이미지 학습 없이 정적 glTF 표면을 타원형 Gaussian으로 표현한다. 두 방식은 조명·재질·후처리와 원본 그림자 프록시를 공유한다. 기본값은 Polygon, 새 GI 옵션은 끔이다.

## 실행 순서

저장소 루트, [Sponza 통합 씬 설치](../sponza.md) 기준이다. 일반 glTF도 `scripts/view-sponza.sh` 대신 `./build-release/gltf_viewer 모델.gltf`로 실행할 수 있다.

```sh
cmake -S . -B build-release -DCMAKE_BUILD_TYPE=Release
cmake --build build-release -j
ctest --test-dir build-release --output-on-failure
export GLTF_VIEWER="$PWD/build-release/gltf_viewer"
scripts/view-sponza.sh --list-models
# 선택 사항. 같은 배치에서 한 번씩 실행한다.
scripts/view-sponza.sh --cook-splats cache/splats
scripts/view-sponza.sh --bake-gi cache/gi --texture-size 512
scripts/view-sponza.sh --splat-cache cache/splats --gi-cache cache/gi \
  --probes --reflections --ssgi --gaussian camera
```

바로 보려면 `scripts/view-sponza.sh --gaussian camera --focus camera --ssgi`. F1 → Scene Objects에서 환경 4그룹과 테스트 모델 12종을 제어한다. F3는 제출량과 패스 구간을 표시한다.

## 진행 상태와 인수 기준

| 단계 | 상태 | 확인 내용 |
|---|---|---|
| 0 기준선 | 완료 | 기존 CTest, `pbr.gltf` 기본 Polygon BMP 회귀 비교 |
| 1 객체·계측 | 구현 | 종류별 가시성·렌더링 모드, GPU 구간·할당량 |
| 2 공통 PBR | 구현 | `surface.glsl` / `pbr.glsl`을 두 표현이 공유 |
| 3 GI | 구현 | 3개 프리셋 베이크, 반사 근사, SSGI, 불일치 시 캐시 사용 중단 |
| 4 변환 | 구현 | 결정적 샘플·UV·LOD·캐시 손상 테스트 |
| 5–6 혼합 렌더링 | 구현 | 불투명 깊이·가중 합성, MASK·BLEND, 라이팅·Resolve 연결 |
| 7 전체 순회 | 검증 | 12/12종에서 화면 출력 및 96개 배치의 Gaussian draw 408/408개 제출 확인 |
| 8 비교 도구 | 구현 | 테스트 에셋 영상·차영상·품질 요약, 합성 데이터 통계·차트 확인 |
| 9 비교 실험 | **보류** | 모델 배치·카메라 고정 후 실제 시간/메모리 측정, 화질 비교 및 결과 기록 |

## 다음 세션

1. `--list-models`와 `--sweep`을 확인하고 대표 배치 카메라가 벽이나 다른 물체에 가려지는지 점검한다.
2. 얇은 잎·데칼·근접 실루엣·빛 누출을 확인한다. 필요 시 샘플 예산 및 Probe 간격을 조정하고 캐시 버전을 갱신한다.
3. [측정 절차](05-benchmark.md)대로 실행한다. 출력 검증은 성능 우위나 화질 동등성을 의미하지 않는다.
