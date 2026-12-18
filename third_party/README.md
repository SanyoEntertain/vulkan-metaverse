# 외부 의존성 고지

## 저장소에 포함된 소스

라이선스 전문은 각 헤더 또는 소스에 있습니다.

- [`bc7enc/bc7enc.cpp` 및 `bc7enc.h`](https://github.com/richgel999/bc7enc_rdo/tree/b9438627eef73a1157e84201b6fa6eb2ffd6d9f0): Richard Geldreich, Jr.의 BC7 인코더, 커밋 `b9438627eef73a1157e84201b6fa6eb2ffd6d9f0` (MIT 또는 퍼블릭 도메인, `bc7enc.cpp` 하단 참조).
- [`cgltf.h`](https://github.com/jkuhlmann/cgltf/blob/v1.15/cgltf.h): cgltf v1.15 (MIT).
- [`stb_image.h`](https://github.com/nothings/stb/blob/f0569113c93ad095470c54bf34a17b36646bbbb5/stb_image.h): stb_image v2.30, 커밋 `f0569113c93ad095470c54bf34a17b36646bbbb5` (퍼블릭 도메인 또는 MIT).

## 빌드 시 가져오는 소스

[Dear ImGui v1.92.5](https://github.com/ocornut/imgui/tree/v1.92.5) (MIT)는 저장소에 포함하지 않습니다. CMake FetchContent에서 버전과 SHA-256을 고정합니다. 오프라인 설정은 [빌드 방법](../README.md#빌드-및-실행)을 참고하세요.
