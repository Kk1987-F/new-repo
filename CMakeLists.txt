cmake_minimum_required(VERSION 3.20)
project(stratum_engine VERSION 0.1.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_CXX_SCAN_FOR_MODULES OFF)

include(cmake/Dependencies.cmake)

# P2：Vulkan 后端只用 SDK 头/loader，不引入 volk；SPIR-V 由 tools/build_spirv.py 生成。
find_package(Vulkan REQUIRED)
find_package(Python3 COMPONENTS Interpreter QUIET)
set(STRATUM_SPIRV_DIR "${CMAKE_CURRENT_BINARY_DIR}/spirv")
find_program(GLSLANG_VALIDATOR NAMES glslangValidator glslangValidator.exe
  HINTS "$ENV{VULKAN_SDK}/Bin" "$ENV{VULKAN_SDK}/bin")

# 文档 §7：-Wall -Werror。A2 要求 warning 也按 error 处理。
if(MSVC)
  add_compile_options(/W4 /WX /permissive- /utf-8 /Zc:__cplusplus)
else()
  add_compile_options(-Wall -Wextra -Werror)
endif()

# 平台无关层：RHI 契约、Null 后端、排序队列、场景/资源/渲染辅助。
# 不链接任何图形 API，保证 A2（Null 构建）与 A4（数字等价）成立。
add_library(stratum_core STATIC
  src/rhi/null/null_backend.cpp
  src/render/render_queue.cpp
  src/render/renderer.cpp
  src/render/post_process.cpp
  src/render/render_stats.cpp
  src/render/sprite_batch.cpp
  src/scene/world.cpp
  src/scene/scene_document.cpp
  src/scene/particle_system.cpp
  src/debug/debug_draw.cpp
  src/asset/gltf_loader.cpp
  src/asset/font_atlas.cpp
  src/asset/texture_loader.cpp
  src/asset/image_io.cpp
  src/asset/stb_impl.cpp
)
target_include_directories(stratum_core PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/include)
target_include_directories(stratum_core PRIVATE ${stb_SOURCE_DIR})
target_link_libraries(stratum_core PUBLIC glm::glm EnTT::EnTT)

# 后端层：factory 是唯一分派点（I4），GL 符号只出现在 src/rhi/gl，Vulkan 符号只出现在 src/rhi/vulkan。
add_library(stratum_vulkan STATIC
  src/rhi/vulkan/vulkan_backend.cpp
)
target_include_directories(stratum_vulkan PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/include)
target_link_libraries(stratum_vulkan PUBLIC stratum_core Vulkan::Vulkan glfw)
target_compile_definitions(stratum_vulkan PRIVATE "STRATUM_SPIRV_DIR=\"${STRATUM_SPIRV_DIR}\"")

add_library(stratum_gl STATIC
  src/rhi/factory.cpp
  src/rhi/gl/gl_backend.cpp
  src/rhi/gl/gl_convert.cpp
)
target_link_libraries(stratum_gl PUBLIC stratum_core glfw stratum_vulkan)
if(WIN32)
  target_link_libraries(stratum_gl PRIVATE opengl32)
endif()

# 窗口层：GLFW 只在 src/platform/window.cpp 内出现。
add_library(stratum_platform STATIC
  src/platform/window.cpp
)
target_include_directories(stratum_platform PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/include)
target_link_libraries(stratum_platform PUBLIC glfw)

# P1 编辑器：Dear ImGui（docking）+ GLFW/OpenGL3 后端。第三方代码关闭告警。
add_library(stratum_imgui STATIC
  ${imgui_SOURCE_DIR}/imgui.cpp
  ${imgui_SOURCE_DIR}/imgui_draw.cpp
  ${imgui_SOURCE_DIR}/imgui_tables.cpp
  ${imgui_SOURCE_DIR}/imgui_widgets.cpp
  ${imgui_SOURCE_DIR}/backends/imgui_impl_glfw.cpp
  ${imgui_SOURCE_DIR}/backends/imgui_impl_opengl3.cpp
)
target_include_directories(stratum_imgui PUBLIC ${imgui_SOURCE_DIR} ${imgui_SOURCE_DIR}/backends)
target_link_libraries(stratum_imgui PUBLIC glfw)
if(WIN32)
  target_link_libraries(stratum_imgui PRIVATE opengl32)
endif()
if(MSVC)
  target_compile_options(stratum_imgui PRIVATE /w)
else()
  target_compile_options(stratum_imgui PRIVATE -w)
endif()

add_library(stratum_editor STATIC
  src/editor/editor.cpp
)
target_include_directories(stratum_editor PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/include)
target_link_libraries(stratum_editor PUBLIC stratum_core stratum_imgui)
if(WIN32)
  target_link_libraries(stratum_editor PRIVATE opengl32)
endif()

add_executable(stratum_app app/main.cpp)
target_link_libraries(stratum_app PRIVATE stratum_gl stratum_platform stratum_editor)

# SPIR-V：仓库不存二进制；每次构建从 src/render 的内嵌 GLSL 提取并编译（C1 保证零改动）。
if(Python3_Interpreter_FOUND AND GLSLANG_VALIDATOR)
  add_custom_target(stratum_spirv ALL
    COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/tools/build_spirv.py
            --root ${CMAKE_CURRENT_SOURCE_DIR}
            --out ${STRATUM_SPIRV_DIR}
            --glslang "${GLSLANG_VALIDATOR}"
    WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}
    COMMENT "stratum: GLSL -> SPIR-V"
    VERBATIM)
  add_dependencies(stratum_app stratum_spirv)
else()
  message(WARNING "stratum: 缺少 Python3 或 glslangValidator，Vulkan 后端将无法读取 SPIR-V")
endif()

add_executable(stratum_tests
  tests/test_main.cpp
  tests/test_sort_key.cpp
  tests/test_render_queue.cpp
  tests/test_scene_document.cpp
)
target_link_libraries(stratum_tests PRIVATE stratum_gl)

enable_testing()
add_test(NAME stratum_tests COMMAND stratum_tests)
set_tests_properties(stratum_tests PROPERTIES WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR})

# A1 附加判据：每个公共头文件单独编译通过（等价 -fsyntax-only，只带标准库）。
set(STRATUM_PUBLIC_HEADERS
  include/stratum/rhi/types.h
  include/stratum/rhi/irhi.h
  include/stratum/rhi/sort_key.h
  include/stratum/render/render_queue.h
  include/stratum/render/renderer.h
  include/stratum/render/post_process.h
  include/stratum/render/render_stats.h
  include/stratum/render/camera.h
  include/stratum/render/sprite_batch.h
  include/stratum/scene/world.h
  include/stratum/scene/scene_document.h
  include/stratum/scene/components.h
  include/stratum/debug/debug_draw.h
  include/stratum/editor/editor.h
  include/stratum/asset/mesh.h
  include/stratum/asset/gltf_loader.h
  include/stratum/asset/texture.h
  include/stratum/asset/font_atlas.h
  include/stratum/asset/image_io.h
  include/stratum/platform/window.h
)
set(_self_contained_sources "")
foreach(_hdr IN LISTS STRATUM_PUBLIC_HEADERS)
  get_filename_component(_name "${_hdr}" NAME_WE)
  string(REPLACE "include/" "" _inc "${_hdr}")
  set(_src "${CMAKE_CURRENT_BINARY_DIR}/self_contained/${_name}.cpp")
  file(WRITE "${_src}" "#include \"${_inc}\"\n")
  list(APPEND _self_contained_sources "${_src}")
endforeach()
add_library(stratum_header_check OBJECT ${_self_contained_sources})
target_include_directories(stratum_header_check PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/include)
target_link_libraries(stratum_header_check PRIVATE glm::glm EnTT::EnTT)
