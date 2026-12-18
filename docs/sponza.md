# Sponza 통합 씬

[목차](README.md) · [모델 제어](plans/04-object-management.md) · [비교 절차](plans/05-benchmark.md)

## 설치와 실행

[실행 스크립트](../scripts/view-sponza.sh)는 항상 건물·커튼·아이비·사이프러스 두 그루와 12종의 테스트 모델 96개를 불러온다. 별도 프리셋 인자는 없다.

1. `samples/sponza_samples/` 아래에 Intel 원본 `main_sponza`, `pkg_a_curtains`, `pkg_b_ivy`, `pkg_c_trees`를 상대 경로를 유지해 푼다.
2. [에셋 목록](../scripts/sponza-assets.tsv)의 ZIP을 준비하고 아래 가져오기 명령을 실행한다. 기존 `samples/sponza_samples/stress_assets/<id>/` 설치는 그대로 읽는다. 필요한 파일이 없으면 기본 씬으로 대체하지 않고 경로를 표시한다.
3. 재배포·출판 전 각 패키지의 `credits_license.txt`와 이용 조건을 확인한다.

```sh
python3 scripts/import-sponza-assets.py /path/to/zips
cmake -S . -B build-release -DCMAKE_BUILD_TYPE=Release
cmake --build build-release -j
./scripts/view-sponza.sh
```

실행 파일은 `GLTF_VIEWER`를 우선하고 미지정 시 `build-release/gltf_viewer`, `build/gltf_viewer` 순으로 찾는다. 시작 카메라는 `PhysCamera001`, 상층 카메라는 `--camera PhysCamera002`다. `--preset Daylight|Sunset|Night`로 조명을 선택한다.

## 텍스처 캐시 준비 (선택)

```sh
./scripts/view-sponza.sh --cook-assets samples/sponza_samples/cache/textures
./scripts/view-sponza.sh --cook-splats cache/splats
./scripts/view-sponza.sh --bake-gi cache/gi --texture-size 512
./scripts/view-sponza.sh --probes --reflections --ssgi --gaussian camera
```

세 캐시 경로를 자동으로 읽지만 원본은 계속 필요하다. 텍스처는 기본 2048 제한이며 `--no-asset-cache`로 KTX2를 끌 수 있다. Gaussian은 캐시가 없으면 최초 전환 시 생성한다. GI는 환경만 베이크하며 이전 전체 씬용 캐시와 호환되지 않는다. 조명 기능은 UI 또는 옵션에서 켠다.

## 확인

```sh
./scripts/view-sponza.sh --list-models
./scripts/view-sponza.sh --size 640x360 --sweep captures/group-coverage
./scripts/view-sponza.sh --solo camera --gaussian camera
```

`--hide tests`는 테스트 모델을 그리지 않지만 에셋은 로드된다. 예전 기본 씬만 로드했을 때와 메모리 조건이 다르다. [이전 측정 기록](performance.md)은 현재 성능으로 인용하지 않는다.
