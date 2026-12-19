// P2 调试绘制实现：世界线段 → 面向相机的细 quad；屏幕线段 → NDC quad。
#include "stratum/debug/debug_draw.h"

#include <cmath>

namespace stratum::debug {
namespace {

constexpr float kThickness = 0.03f;
constexpr float kScreenThickness = 1.5f;
constexpr float kMinLength = 1e-4f;

constexpr int kEdges[12][2] = {{0, 1}, {1, 2}, {2, 3}, {3, 0}, {4, 5}, {5, 6},
                               {6, 7}, {7, 4}, {0, 4}, {1, 5}, {2, 6}, {3, 7}};

}  // namespace

void DebugDraw::BeginFrame() {
  m_world.clear();
  m_screen.clear();
}

void DebugDraw::AddWireAabb(const glm::vec3& min, const glm::vec3& max, const glm::vec4& color) {
  const glm::vec3 corners[8] = {
      {min.x, min.y, min.z}, {max.x, min.y, min.z}, {max.x, max.y, min.z}, {min.x, max.y, min.z},
      {min.x, min.y, max.z}, {max.x, min.y, max.z}, {max.x, max.y, max.z}, {min.x, max.y, max.z},
  };
  for (const auto& edge : kEdges) {
    m_world.push_back(Segment3{corners[edge[0]], corners[edge[1]], color});
  }
}

void DebugDraw::AddWireBox(const glm::mat4& model, const glm::vec3& min, const glm::vec3& max,
                           const glm::vec4& color) {
  const glm::vec3 corners[8] = {
      {min.x, min.y, min.z}, {max.x, min.y, min.z}, {max.x, max.y, min.z}, {min.x, max.y, min.z},
      {min.x, min.y, max.z}, {max.x, min.y, max.z}, {max.x, max.y, max.z}, {min.x, max.y, max.z},
  };
  glm::vec3 transformed[8];
  for (int i = 0; i < 8; ++i) transformed[i] = glm::vec3(model * glm::vec4(corners[i], 1.0f));
  for (const auto& edge : kEdges) {
    m_world.push_back(Segment3{transformed[edge[0]], transformed[edge[1]], color});
  }
}

void DebugDraw::AddRect2D(const glm::vec2& topLeft, const glm::vec2& size, const glm::vec4& color) {
  const glm::vec2 a = topLeft;
  const glm::vec2 b = topLeft + glm::vec2(size.x, 0.0f);
  const glm::vec2 c = topLeft + size;
  const glm::vec2 d = topLeft + glm::vec2(0.0f, size.y);
  m_screen.push_back(Segment2{a, b, color});
  m_screen.push_back(Segment2{b, c, color});
  m_screen.push_back(Segment2{c, d, color});
  m_screen.push_back(Segment2{d, a, color});
}

void DebugDraw::AddLine2D(const glm::vec2& a, const glm::vec2& b, const glm::vec4& color) {
  m_screen.push_back(Segment2{a, b, color});
}

void DebugDraw::FlushWorld(render::SpriteBatch& sprites, const render::Camera3D& camera, std::uint16_t atlas,
                           const glm::vec2& uvMin, const glm::vec2& uvMax) {
  const glm::mat4 view = camera.View();
  for (const Segment3& segment : m_world) {
    const glm::vec3 viewA = glm::vec3(view * glm::vec4(segment.a, 1.0f));
    const glm::vec3 viewB = glm::vec3(view * glm::vec4(segment.b, 1.0f));
    const float dx = viewB.x - viewA.x;
    const float dy = viewB.y - viewA.y;
    const float length = std::sqrt(dx * dx + dy * dy);
    if (length < kMinLength) continue;
    const float angleDeg = glm::degrees(std::atan2(dy, dx));
    const glm::vec3 midpoint = (segment.a + segment.b) * 0.5f;
    sprites.AddWorldSprite(rhi::layer::kDebugLines3D, atlas, midpoint, {length, kThickness}, angleDeg,
                           segment.color, uvMin, uvMax);
  }
}

void DebugDraw::FlushScreen(render::SpriteBatch& sprites, const rhi::Extent2D& extent, std::uint16_t atlas,
                            const glm::vec2& uvMin, const glm::vec2& uvMax) {
  (void)extent;
  for (const Segment2& segment : m_screen) {
    const glm::vec2 delta = segment.b - segment.a;
    const float length = glm::length(delta);
    if (length < kMinLength) continue;
    const float angleDeg = glm::degrees(std::atan2(delta.y, delta.x));
    const glm::vec2 size{length, kScreenThickness};
    const glm::vec2 center = (segment.a + segment.b) * 0.5f;
    sprites.AddScreenSprite(rhi::layer::kOverlay, atlas, center - size * 0.5f, size, angleDeg,
                            segment.color, uvMin, uvMax);
  }
}

}  // namespace stratum::debug
