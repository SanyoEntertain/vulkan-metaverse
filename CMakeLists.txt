cmake_minimum_required(VERSION 3.24)
project(gltf_viewer LANGUAGES CXX)

find_package(SDL3 3.2 REQUIRED CONFIG)
find_package(Vulkan 1.4 REQUIRED COMPONENTS glslc)

set(shader_dir "${CMAKE_CURRENT_BINARY_DIR}/shaders")
foreach(shader IN ITEMS scene.vert scene.frag)
    add_custom_command(
        OUTPUT "${shader_dir}/${shader}.spv"
        COMMAND "${CMAKE_COMMAND}" -E make_directory "${shader_dir}"
        COMMAND Vulkan::glslc --target-env=vulkan1.4
                "${CMAKE_CURRENT_SOURCE_DIR}/shaders/${shader}" -o "${shader_dir}/${shader}.spv"
        DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/shaders/${shader}"
        VERBATIM)
    list(APPEND shader_outputs "${shader_dir}/${shader}.spv")
endforeach()
add_custom_target(viewer_shaders DEPENDS ${shader_outputs})

set(CMAKE_CXX_EXTENSIONS OFF)
add_library(viewer_scene STATIC src/scene.cpp src/third_party.cpp)
target_compile_features(viewer_scene PUBLIC cxx_std_20)
target_include_directories(viewer_scene PUBLIC src)
target_include_directories(viewer_scene SYSTEM PRIVATE third_party)

add_executable(gltf_viewer src/main.cpp src/renderer.cpp)
add_dependencies(gltf_viewer viewer_shaders)
target_compile_definitions(gltf_viewer PRIVATE VIEWER_SHADER_DIR="${shader_dir}")
target_link_libraries(gltf_viewer PRIVATE viewer_scene SDL3::SDL3 Vulkan::Vulkan)
if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
    foreach(target IN ITEMS gltf_viewer viewer_scene)
        target_compile_options(${target} PRIVATE -Wall -Wextra -Wpedantic -Wno-missing-field-initializers)
    endforeach()
endif()

include(CTest)
if(BUILD_TESTING)
    add_executable(scene_tests tests/scene_tests.cpp)
    target_link_libraries(scene_tests PRIVATE viewer_scene)
    add_test(NAME scene_and_camera COMMAND scene_tests "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures")
endif()
