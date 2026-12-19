#pragma once
// P2 调试绘制：线框 / AABB / 2D 碰撞形状预留（无物理，只有绘制接口）。
// 只用 SpriteBatch 的细 quad 表现线段，不新增 pipeline，也不改 render/。
#include <cstdint>
#include <vector>

#include <glm/glm.hpp>

#include "stratum/render/camera.h"
#include "stratum/render/sprite_batch.h"
#include "stratum/rhi/types.h"

namespace stratum::debug {

class DebugDraw {
 public:
  void BeginFrame();

  // 3D：世界空间 AABB 的 12 条棱。
  void AddWireAabb(const glm::vec3& min, const glm::vec3& max, const glm::vec4& color);
  // 3D：带模型变换的线框盒（用于网格实例）。
  void AddWireBox(const glm::mat4& model, const glm::vec3& min, const glm::vec3& max, const glm::vec4& color);

  // 2D：屏幕空间矩形/线段（像素坐标，左上原点）。为将来的 2D 碰撞形状预留。
  void AddRect2D(const glm::vec2& topLeft, const glm::vec2& size, const glm::vec4& color);
  void AddLine2D(const glm::vec2& a, const glm::vec2& b, const glm::vec4& color);

  void FlushWorld(render::SpriteBatch& sprites, const render::Camera3D& camera, std::uint16_t atlas,
                  const glm::vec2& uvMin, const glm::vec2& uvMax);
  void FlushScreen(render::SpriteBatch& sprites, const rhi::Extent2D& extent, std::uint16_t atlas,
                   const glm::vec2& uvMin, const glm::vec2& uvMax);

  std::uint32_t WorldLineCount() const { return static_cast<std::uint32_t>(m_world.size()); }
  std::uint32_t ScreenLineCount() const { return static_cast<std::uint32_t>(m_screen.size()); }

 private:
  struct Segment3 {
    glm::vec3 a{0.0f};
    glm::vec3 b{0.0f};
    glm::vec4 color{1.0f};
  };
  struct Segment2 {
    glm::vec2 a{0.0f};
    glm::vec2 b{0.0f};
    glm::vec4 color{1.0f};
  };

  std::vector<Segment3> m_world;
  std::vector<Segment2> m_screen;
};

}  // namespace stratum::debug
