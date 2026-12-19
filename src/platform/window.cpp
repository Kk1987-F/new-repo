// 平台窗口实现：GLFW 只出现在本文件，不进入公共头（I1）。
#include "stratum/platform/window.h"

#include <cstdio>

#include <GLFW/glfw3.h>

namespace stratum::platform {
namespace {

int ToGlfwKey(Key key) {
  switch (key) {
    case Key::W: return GLFW_KEY_W;
    case Key::A: return GLFW_KEY_A;
    case Key::S: return GLFW_KEY_S;
    case Key::D: return GLFW_KEY_D;
    case Key::Q: return GLFW_KEY_Q;
    case Key::E: return GLFW_KEY_E;
    case Key::LeftShift: return GLFW_KEY_LEFT_SHIFT;
    case Key::LeftControl: return GLFW_KEY_LEFT_CONTROL;
    case Key::Escape: return GLFW_KEY_ESCAPE;
  }
  return GLFW_KEY_UNKNOWN;
}

void OnGlfwError(int code, const char* description) {
  std::fprintf(stderr, "glfw error %d: %s\n", code, description);
}

}  // namespace

Window::~Window() { Destroy(); }

bool Window::Create(const WindowDesc& desc) {
  glfwSetErrorCallback(OnGlfwError);
  if (glfwInit() == GLFW_FALSE) {
    std::fprintf(stderr, "stratum: glfwInit failed\n");
    return false;
  }

  if (desc.api == WindowApi::None) {
    glfwWindowHint(GLFW_CLIENT_API, GLFW_NO_API);
  } else {
    glfwWindowHint(GLFW_CONTEXT_VERSION_MAJOR, 4);
    glfwWindowHint(GLFW_CONTEXT_VERSION_MINOR, 6);
    glfwWindowHint(GLFW_OPENGL_PROFILE, GLFW_OPENGL_CORE_PROFILE);
    glfwWindowHint(GLFW_OPENGL_FORWARD_COMPAT, GLFW_TRUE);
  }
  glfwWindowHint(GLFW_RESIZABLE, GLFW_TRUE);

  GLFWwindow* window = glfwCreateWindow(static_cast<int>(desc.width), static_cast<int>(desc.height), desc.title,
                                        nullptr, nullptr);
  if (window == nullptr) {
    std::fprintf(stderr, "stratum: glfwCreateWindow failed (需要 OpenGL 4.6 core 或 Vulkan surface)\n");
    glfwTerminate();
    return false;
  }

  if (desc.api == WindowApi::OpenGL) {
    glfwMakeContextCurrent(window);
    glfwSwapInterval(desc.vsync ? 1 : 0);
  }
  glfwSetInputMode(window, GLFW_CURSOR, GLFW_CURSOR_DISABLED);
  if (glfwRawMouseMotionSupported() == GLFW_TRUE) {
    glfwSetInputMode(window, GLFW_RAW_MOUSE_MOTION, GLFW_TRUE);
  }

  int width = 0;
  int height = 0;
  glfwGetFramebufferSize(window, &width, &height);
  m_window = window;
  m_lastTime = glfwGetTime();
  m_fbWidth = static_cast<std::uint32_t>(width < 0 ? 0 : width);
  m_fbHeight = static_cast<std::uint32_t>(height < 0 ? 0 : height);
  m_hasCursor = false;
  m_resized = false;
  return true;
}

void Window::Destroy() {
  if (m_window == nullptr) return;
  glfwDestroyWindow(static_cast<GLFWwindow*>(m_window));
  m_window = nullptr;
  glfwTerminate();
}

bool Window::Valid() const { return m_window != nullptr; }

void* Window::NativeHandle() const { return m_window; }

bool Window::Poll() {
  if (m_window == nullptr) return false;
  glfwPollEvents();
  int width = 0;
  int height = 0;
  glfwGetFramebufferSize(static_cast<GLFWwindow*>(m_window), &width, &height);
  const std::uint32_t newWidth = static_cast<std::uint32_t>(width < 0 ? 0 : width);
  const std::uint32_t newHeight = static_cast<std::uint32_t>(height < 0 ? 0 : height);
  if (newWidth != m_fbWidth || newHeight != m_fbHeight) {
    m_fbWidth = newWidth;
    m_fbHeight = newHeight;
    m_resized = true;
  }
  return glfwWindowShouldClose(static_cast<GLFWwindow*>(m_window)) == GLFW_FALSE;
}

float Window::Tick() {
  const double now = glfwGetTime();
  const float dt = static_cast<float>(now - m_lastTime);
  m_lastTime = now;
  return dt;
}

double Window::Time() const { return glfwGetTime(); }

bool Window::IsKeyDown(Key key) const {
  if (m_window == nullptr) return false;
  return glfwGetKey(static_cast<GLFWwindow*>(m_window), ToGlfwKey(key)) == GLFW_PRESS;
}

bool Window::IsMouseButtonDown(MouseButton button) const {
  if (m_window == nullptr) return false;
  const int glfwButton = button == MouseButton::Left ? GLFW_MOUSE_BUTTON_LEFT : GLFW_MOUSE_BUTTON_RIGHT;
  return glfwGetMouseButton(static_cast<GLFWwindow*>(m_window), glfwButton) == GLFW_PRESS;
}

MouseDelta Window::ConsumeMouseDelta() {
  MouseDelta delta;
  if (m_window == nullptr) return delta;
  double x = 0.0;
  double y = 0.0;
  glfwGetCursorPos(static_cast<GLFWwindow*>(m_window), &x, &y);
  if (m_hasCursor) {
    delta.x = static_cast<float>(x) - m_lastCursorX;
    delta.y = static_cast<float>(y) - m_lastCursorY;
  }
  m_lastCursorX = static_cast<float>(x);
  m_lastCursorY = static_cast<float>(y);
  m_hasCursor = true;
  return delta;
}

void Window::SetCursorCaptured(bool captured) {
  if (m_window == nullptr) return;
  glfwSetInputMode(static_cast<GLFWwindow*>(m_window), GLFW_CURSOR,
                   captured ? GLFW_CURSOR_DISABLED : GLFW_CURSOR_NORMAL);
}

std::uint32_t Window::Width() const { return m_fbWidth; }

std::uint32_t Window::Height() const { return m_fbHeight; }

bool Window::ConsumeResized() {
  const bool resized = m_resized;
  m_resized = false;
  return resized;
}

}  // namespace stratum::platform
