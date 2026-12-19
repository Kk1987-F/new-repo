# 第三方依赖锁定（§7）：tag/commit 固定，避免上游漂移导致 gate 结果不可复现。
# 用归档 URL 而非 GIT_REPOSITORY：本机 BuildTools 环境未安装 git，URL 方式离线缓存后同样可复现。
include(FetchContent)

set(FETCHCONTENT_QUIET OFF)

# GLFW 3.4：窗口 / GL 上下文 / 输入。
FetchContent_Declare(glfw
  URL https://github.com/glfw/glfw/archive/refs/tags/3.4.tar.gz
  DOWNLOAD_EXTRACT_TIMESTAMP TRUE
)
set(GLFW_BUILD_DOCS OFF CACHE BOOL "" FORCE)
set(GLFW_BUILD_TESTS OFF CACHE BOOL "" FORCE)
set(GLFW_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
set(GLFW_INSTALL OFF CACHE BOOL "" FORCE)

# GLM 1.0.1：P0 只用于矩阵/向量，不引入 GLM_ENABLE_EXPERIMENTAL。
FetchContent_Declare(glm
  URL https://github.com/g-truc/glm/archive/refs/tags/1.0.1.tar.gz
  DOWNLOAD_EXTRACT_TIMESTAMP TRUE
)
set(GLM_BUILD_TESTS OFF CACHE BOOL "" FORCE)
set(GLM_BUILD_INSTALL OFF CACHE BOOL "" FORCE)

# stb：无 tag，锁定 master commit（2026-12-11）。
FetchContent_Declare(stb
  URL https://github.com/nothings/stb/archive/21866938dc8288aec83f31bb02e655a0d3847cd7.tar.gz
  DOWNLOAD_EXTRACT_TIMESTAMP TRUE
)

# EnTT 3.13.2：场景注册表（P0 只用到 registry + view，P1 继续使用）。
FetchContent_Declare(entt
  URL https://github.com/skypjack/entt/archive/refs/tags/v3.13.2.tar.gz
  DOWNLOAD_EXTRACT_TIMESTAMP TRUE
)

# Dear ImGui v1.91.9b docking：P1 编辑器五面板。
FetchContent_Declare(imgui
  URL https://github.com/ocornut/imgui/archive/refs/tags/v1.91.9b-docking.tar.gz
  DOWNLOAD_EXTRACT_TIMESTAMP TRUE
)

# spdlog：P1 接入（P0 的 StatsPrinter 用 printf）。当前不下载，避免在无 git 的构建机上
# 因网络抖动阻塞配置；P1 启用时按 v1.14.1 锁定。
set(STRATUM_ENABLE_SPDLOG OFF CACHE BOOL "Fetch spdlog (P1 logging)")
if(STRATUM_ENABLE_SPDLOG)
  FetchContent_Declare(spdlog
    URL https://github.com/gabime/spdlog/archive/refs/tags/v1.14.1.tar.gz
    DOWNLOAD_EXTRACT_TIMESTAMP TRUE
  )
  set(SPDLOG_BUILD_EXAMPLE OFF CACHE BOOL "" FORCE)
  set(SPDLOG_BUILD_TESTS OFF CACHE BOOL "" FORCE)
  set(SPDLOG_BUILD_BENCH OFF CACHE BOOL "" FORCE)
  set(SPDLOG_INSTALL OFF CACHE BOOL "" FORCE)
endif()

FetchContent_MakeAvailable(glfw glm stb entt imgui)
if(STRATUM_ENABLE_SPDLOG)
  FetchContent_MakeAvailable(spdlog)
endif()
