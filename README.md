# glTF Viewer

Linux용 Vulkan 1.4 glTF 뷰어입니다. HDR PBR, 그림자, 화면 공간 AO, 후처리와 Dear ImGui 패널을 지원합니다. [모델 종류별 Gaussian 전환·Probe GI·SSGI 실행 방법](docs/plans/README.md) · [문서 목차](docs/README.md)

## 빌드 및 실행

C++20 컴파일러, CMake 3.24+, SDL 3.2+, Vulkan 1.4 헤더·로더·드라이버와 Vulkan 1.4를 지원하는 `glslc`가 필요합니다. Fedora 예시:

```sh
sudo dnf install gcc-c++ cmake SDL3-devel vulkan-loader-devel vulkan-headers glslc vulkan-validation-layers
cmake -S . -B build -DCMAKE_BUILD_TYPE=Debug
cmake --build build -j
./build/gltf_viewer /path/to/scene.glb
```

`.gltf`의 외부 버퍼·이미지는 원래 상대 경로에 두세요. 빌드로 생성한 `build/shaders/`는 실행에도 필요합니다. CMake는 Dear ImGui v1.92.5의 SHA-256을 확인합니다. 오프라인 빌드에는 해당 버전을 미리 풀고 `-DFETCHCONTENT_SOURCE_DIR_IMGUI=/absolute/path/to/imgui`를 지정하세요.

[Sponza 통합 씬](docs/sponza.md)은 `./scripts/view-sponza.sh`로 실행합니다. 환경 4그룹과 테스트 모델 12종(96개 배치)을 항상 로드합니다. F1 → Scene Objects에서 종류별 표시와 Polygon/Gaussian을 전환합니다. 예: `./scripts/view-sponza.sh --solo camera --gaussian camera`. 원본 에셋은 저장소에 포함되지 않습니다.

## 조작

- UI 밖 왼쪽 클릭 / `Esc`: 마우스 캡처 / 해제. 캡처 중 마우스로 시선을 돌리고 `WASD`로 비행합니다. `E` / `Q`는 상승 / 하강, `Shift`는 가속입니다.
- `R`: Focus 중이면 대상, 아니면 선택한 시작 카메라로 복귀. 카메라를 선택하지 않았다면 씬 전체를 다시 프레이밍합니다.
- `F1` / `F3`: 씬 제어 / 성능 패널 표시 전환. [패널·씬 합성 옵션](docs/ui.md) 또는 `./build/gltf_viewer --help`를 참고하세요.

## 지원 범위

정적 삼각형 메시와 노드 계층, sparse·interleaved accessor, PNG/JPEG, Metallic-Roughness, `MASK`·`BLEND`, 텍스처 변환, unlit, 발광 강도, 점·스폿·방향광을 지원합니다. 교차 투명체는 정렬 오차가 생길 수 있고 일반 glTF 광원은 개별 그림자를 만들지 않습니다. 애니메이션·스키닝·모프·Draco·Meshopt·외부 `KHR_texture_basisu`는 미지원이며, 미지원 필수 확장은 오류로 표시합니다.

## 검증

```sh
ctest --test-dir build --output-on-failure
VK_LAYER_VALIDATE_SYNC=1 ./build/gltf_viewer --frames 30 tests/fixtures/sparse-scene.gltf
```

CTest는 별도 에셋이나 창 없이 씬·카메라·재질·조명을 검증합니다. 두 번째 명령은 실제 창을 띄우며 설치된 Vulkan validation layer를 사용하는 Debug 빌드용입니다. 수동 회귀 검증에서는 리사이즈·최소화·복원·종료와 그룹별 가시성·렌더링 모드 전환을 확인하세요. 벤치마크는 [공통 측정 방법](docs/performance.md#공통-측정-방법)을 따릅니다.
