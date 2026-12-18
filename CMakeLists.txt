cmake_minimum_required(VERSION 3.24)
project(gltf_viewer LANGUAGES CXX)

find_package(SDL3 3.2 REQUIRED CONFIG)
find_package(Vulkan 1.4 REQUIRED COMPONENTS glslc)

include(FetchContent)
FetchContent_Declare(imgui
    URL https://codeload.github.com/ocornut/imgui/tar.gz/refs/tags/v1.92.5
    URL_HASH SHA256=0eb50fe9aeba1a51f96b5843c7f630a32ed2e9362d693c61b87e4fa870cf826d
    DOWNLOAD_EXTRACT_TIMESTAMP TRUE)
FetchContent_MakeAvailable(imgui)
add_library(viewer_ui STATIC
    ${imgui_SOURCE_DIR}/imgui.cpp ${imgui_SOURCE_DIR}/imgui_draw.cpp
    ${imgui_SOURCE_DIR}/imgui_tables.cpp ${imgui_SOURCE_DIR}/imgui_widgets.cpp
    ${imgui_SOURCE_DIR}/backends/imgui_impl_sdl3.cpp
    ${imgui_SOURCE_DIR}/backends/imgui_impl_vulkan.cpp)
target_include_directories(viewer_ui SYSTEM PUBLIC ${imgui_SOURCE_DIR} ${imgui_SOURCE_DIR}/backends)
target_link_libraries(viewer_ui PUBLIC SDL3::SDL3 Vulkan::Vulkan)

set(shader_dir "${CMAKE_CURRENT_BINARY_DIR}/shaders")
foreach(shader IN ITEMS scene.vert scene.frag shadow.vert shadow.frag fullscreen.vert resolve.frag post.frag bloom.frag
                        splat.vert splat.frag splat-depth.frag splat-blend.frag normalize.frag ssgi.frag)
    add_custom_command(
        OUTPUT "${shader_dir}/${shader}.spv"
        COMMAND "${CMAKE_COMMAND}" -E make_directory "${shader_dir}"
        COMMAND Vulkan::glslc --target-env=vulkan1.4
                "${CMAKE_CURRENT_SOURCE_DIR}/shaders/${shader}" -o "${shader_dir}/${shader}.spv"
        DEPENDS shaders/${shader} shaders/frame.glsl shaders/pbr.glsl shaders/surface.glsl shaders/probes.glsl
        VERBATIM)
    list(APPEND shader_outputs "${shader_dir}/${shader}.spv")
endforeach()
add_custom_target(viewer_shaders DEPENDS ${shader_outputs})

set(CMAKE_CXX_EXTENSIONS OFF)
find_package(Threads REQUIRED)
add_library(bc7enc STATIC third_party/bc7enc/bc7enc.cpp)
add_library(viewer_scene STATIC src/scene.cpp src/texture.cpp src/third_party.cpp src/lights.cpp
                                src/texture_cache.cpp src/vertices.cpp src/surface.cpp src/probes.cpp)
target_link_libraries(viewer_scene PRIVATE Threads::Threads bc7enc)
target_compile_features(viewer_scene PUBLIC cxx_std_20)
target_include_directories(viewer_scene PUBLIC src)
target_include_directories(viewer_scene SYSTEM PRIVATE third_party)

add_executable(gltf_viewer src/main.cpp src/renderer.cpp src/ui.cpp)
add_dependencies(gltf_viewer viewer_shaders)
target_compile_definitions(gltf_viewer PRIVATE VIEWER_SHADER_DIR="${shader_dir}")
target_link_libraries(gltf_viewer PRIVATE viewer_scene viewer_ui)
if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
    foreach(target IN ITEMS gltf_viewer viewer_scene)
        target_compile_options(${target} PRIVATE -Wall -Wextra -Wpedantic -Wno-missing-field-initializers)
    endforeach()
endif()

include(CTest)
if(BUILD_TESTING)
    add_executable(surface_tests tests/surface_tests.cpp)
    target_link_libraries(surface_tests PRIVATE viewer_scene)
    add_test(NAME surface_and_probes COMMAND surface_tests "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures")
    add_executable(scene_tests tests/scene_tests.cpp)
    target_link_libraries(scene_tests PRIVATE viewer_scene)
    add_test(NAME scene_and_camera COMMAND scene_tests "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures")
    add_executable(asset_tests tests/asset_tests.cpp)
    target_link_libraries(asset_tests PRIVATE viewer_scene)
    add_test(NAME assets COMMAND asset_tests "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures")
    add_executable(lighting_tests tests/lighting_tests.cpp)
    target_link_libraries(lighting_tests PRIVATE viewer_scene)
    add_test(NAME lighting COMMAND lighting_tests "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/lamp.gltf")
endif()
