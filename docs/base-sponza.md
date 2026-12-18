# 기본 Sponza — 실행과 검증 기록

[목차](README.md) · [스트레스 프리셋](sponza-stress.md) · [성능 측정](performance.md)

## 씬 구성과 실행

`samples/sponza_samples/` 아래에 Intel 원본 `main_sponza`, `pkg_a_curtains`, `pkg_b_ivy`, `pkg_c_trees`를 각 폴더에 푼다. glTF의 상대 경로를 유지하고 재배포·출판 시 각 패키지의 `credits_license.txt`를 확인한다. [기본 스크립트](../scripts/view-sponza.sh)는 건물·커튼·아이비·사이프러스 두 그루를 합성한다.

저장소 루트에서 실행한다. `PhysCamera001`이 기본 지상 카메라이고 `PhysCamera002`는 상층 카메라다. 조명은 `Daylight`, `Sunset`, `Night`를 선택할 수 있다.

```sh
cmake -S . -B build-release -DCMAKE_BUILD_TYPE=Release
cmake --build build-release -j
export GLTF_VIEWER="$PWD/build-release/gltf_viewer"
./scripts/view-sponza.sh --camera PhysCamera002 --preset Daylight
```

### 텍스처 캐시 준비 (선택)

```sh
./scripts/view-sponza.sh --cook-assets samples/sponza_samples/cache/textures
./scripts/view-sponza.sh --texture-size 4096
```

스크립트는 위 캐시 경로를 자동으로 읽는다. 기본 최대 변 길이는 2048이고, 캐시를 써도 원본은 필요하다. 원본 경로와 비교하려면 `--no-asset-cache`를 사용한다. [캐시 형식](rendering/materials.md) · [메모리 실측](performance.md)

## 비교와 이전 검증 기록

```sh
mkdir -p captures
./scripts/view-sponza.sh --camera PhysCamera001 --preset Daylight --benchmark \
  --size 1920x1080 --capture captures/PhysCamera001.bmp
```

같은 조건으로 `PhysCamera002`도 비교한다. Phase 0–5의 원래 검증과 720p·1080p 프레임 시간 표는 **`64d79fe:docs/base-sponza.md`**에 있다. 당시 기준 렌더러는 `2d73dc8`이며, 해당 값은 램프 그림자·다단계 Bloom·정점 패킹·텍스처 전처리 개선 이전 기록이다. 현재 설정의 수치로 인용하지 않는다.
