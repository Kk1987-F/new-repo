#pragma once
// 平台窗口：只暴露原生句柄 void*（I2 例外：OS 窗口句柄不是 GPU 资源）。
// 本头文件不得出现 GLFW/GL 类型，上层通过 platform::Key 访问输入。
#include <cstdint>

namespace stratum::platform {

enum class Key : std::uint8_t { W, A, S, D, Q, E, LeftShift, LeftControl, Escape };
enum class MouseButton : std::uint8_t { Left, Right };
// P2：Vulkan 需要 GLFW_NO_API（不创建 GL 上下文），由后端自己建 surface。
enum class WindowApi : std::uint8_t { OpenGL, None };

struct WindowDesc {
  std::uint32_t width = 1280;
  std::uint32_t height = 720;
  const char* title = "stratum";
  bool vsync = true;
  WindowApi api = WindowApi::OpenGL;
};

struct MouseDelta {
  float x = 0.0f;
  float y = 0.0f;
};

class Window {
 public:
  Window() = default;
  ~Window();
  Window(const Window&) = delete;
  Window& operator=(const Window&) = delete;

  bool Create(const WindowDesc& desc);
  void Destroy();

  bool Valid() const;
  void* NativeHandle() const;  // GLFWwindow*，仅交给 IRHI 的 SwapchainDesc

  bool Poll();          // false = 窗口被要求关闭
  float Tick();         // 返回距上一帧的秒数
  double Time() const;  // 秒，单调递增

  bool IsKeyDown(Key key) const;
  bool IsMouseButtonDown(MouseButton button) const;
  MouseDelta ConsumeMouseDelta();

  void SetCursorCaptured(bool captured);

  std::uint32_t Width() const;
  std::uint32_t Height() const;
  bool ConsumeResized();

 private:
  void* m_window = nullptr;
  double m_lastTime = 0.0;
  float m_lastCursorX = 0.0f;
  float m_lastCursorY = 0.0f;
  bool m_hasCursor = false;
  std::uint32_t m_fbWidth = 0;
  std::uint32_t m_fbHeight = 0;
  bool m_resized = false;
};

}  // namespace stratum::platform
