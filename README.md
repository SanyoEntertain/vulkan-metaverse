# glTF Viewer

Linux용 최소 glTF 2.0 뷰어입니다. SDL3는 창·Vulkan surface·입력만 담당하고, Vulkan 1.4의 Dynamic Rendering과 Synchronization2로 씬을 직접 그립니다. 별도의 SDL GPU 렌더러나 고정된 씬은 사용하지 않습니다.

## 빌드 및 실행

C++20 컴파일러, CMake 3.24+, SDL 3.2+ 개발 패키지, Vulkan 1.4 헤더·로더·드라이버, Vulkan 1.4를 지원하는 `glslc`가 필요합니다. Fedora에서는 개발 도구를 다음과 같이 설치할 수 있습니다.

```sh
sudo dnf install gcc-c++ cmake SDL3-devel vulkan-loader-devel vulkan-headers glslc vulkan-validation-layers
cmake -S . -B build -DCMAKE_BUILD_TYPE=Debug
cmake --build build -j
./build/gltf_viewer /path/to/scene.glb
```

`.gltf`도 같은 방식으로 실행합니다. 상대 URI가 가리키는 `.bin`과 이미지 파일은 원래의 상대 경로에 두어야 합니다. Debug 빌드는 설치된 경우 Khronos validation layer를 활성화합니다. SPIR-V 셰이더는 CMake 빌드에서 생성되므로 생성된 `build/shaders/`를 유지해야 합니다.

## Intel Sponza 합성 씬

`samples/sponza_samples/`에 Intel 파일이 있으면 빌드 후 프리셋을 실행할 수 있습니다.

```sh
./scripts/view-sponza.sh                      # 아트리움 지상층
./scripts/view-sponza.sh --camera PhysCamera002 # 상층에서 아트리움과 아이비 보기
VK_LAYER_VALIDATE_SYNC=1 ./scripts/view-sponza.sh --frames 30
```

프리셋은 본체에 커튼·아이비를 원본 좌표로 얹고, 사이프러스 두 그루를 아트리움 중심선에 배치합니다. 동일 파일을 같은 설정으로 반복해서 배치하면 메시와 텍스처는 한 번만 업로드합니다. 전체 합성 씬에는 454개 draw와 4K base color 텍스처 31장이 있어 초기 로딩에 시간이 걸릴 수 있습니다.

다른 glTF 조합에도 `--addon FILE` 또는 `--addon-at X Y Z FILE`을 반복해서 쓸 수 있습니다. `--cutout`은 바로 앞 애드온의 `BLEND` 재질만 알파 마스크(임계값 0.5)로 근사합니다. Sponza 프리셋은 사이프러스 잎에만 이 옵션을 사용합니다. `--camera NAME`은 본체의 perspective 카메라를 시작 위치·시선·수직 시야각으로 가져오고, `--speed`는 일반 이동 속도를 월드 단위/초로 지정합니다.

Intel 원본 에셋은 이 뷰어에 내장되지 않습니다. 재배포·출판 시 각 패키지의 `credits_license.txt`를 참고하세요.

## 조작

| 입력 | 동작 |
|---|---|
| 왼쪽 클릭 / `Esc` | 마우스 캡처 / 해제 |
| 마우스 | 시선 회전 (yaw·pitch) |
| `W` `A` `S` `D` | 시선 및 좌우 방향으로 비행 |
| `E` / `Q` | 월드 Y축으로 상승 / 하강 |
| `Shift` | 비행 가속 |
| `R` | 시작 카메라로 돌아가기. 미지정 시 씬 전체를 다시 프레이밍 |

이동은 마우스 캡처 중에만 동작합니다. 비행에는 중력, 충돌, 롤이 없습니다.

## 지원 범위

- 기본 씬(미지정 시 첫 씬)의 정적 삼각형 리스트와 노드 계층. 메시를 공유하는 노드, 음수 스케일, 양면 재질을 처리합니다.
- 인덱스가 없는 메시, interleaved·sparse accessor, 정규화된 정점 색상과 UV를 지원합니다. 노멀이 없으면 면 노멀을 생성합니다.
- 불투명 및 알파 마스크(`MASK`) 재질, base color factor, 정점 색상, PNG/JPEG base color 텍스처, 단일 방향광. `KHR_materials_unlit`, `KHR_texture_transform`을 지원합니다.
- 전체 PBR, 씬 광원, 밉맵, 알파 블렌딩, 스키닝, 애니메이션, 그림자, 메시·텍스처 압축은 구현하지 않았습니다. 지원하지 않는 필수 확장은 이름과 함께 오류로 표시합니다. `BLEND`는 `--cutout`을 지정하지 않으면 건너뜁니다. 스키닝된 메시와 지원하지 않는 primitive는 건너뛰고, 모프는 변형 전 메시를 그립니다.

## 검증

```sh
ctest --test-dir build --output-on-failure
VK_LAYER_VALIDATE_SYNC=1 ./build/gltf_viewer --frames 30 /path/to/scene.gltf
```

CTest는 창 없이 씬 로딩, 애드온 합성·인스턴스 공유, 알파 마스크, 카메라 계산을 검증합니다. `--frames N`은 실제 창에서 프레임 N개를 화면 출력한 뒤 종료하는 스모크 테스트용 옵션입니다. 별도 모델 없이 확인하려면 `./build/gltf_viewer tests/fixtures/sparse-scene.gltf`를 실행하세요. 이 에셋은 테스트용이며 앱에 내장되지 않습니다.

`src/scene.cpp`는 glTF를 CPU 씬 데이터로 변환하고, `src/renderer.cpp`는 GPU 업로드와 렌더링을 맡습니다. 입력과 카메라는 `src/main.cpp`와 `src/camera.hpp`에 있습니다.
