#pragma once
// §4.8 / §7：SpriteBatch。世界 2D 按深度排序后按图集 run 合批；屏幕 2D 按 (layer, atlas) run 合批。
#include <cstdint>
#include <vector>

#include <glm/glm.hpp>

#include "stratum/render/camera.h"
#include "stratum/render/render_queue.h"
#include "stratum/render/renderer.h"
#include "stratum/rhi/irhi.h"

namespace stratum::render {

class SpriteBatch {
 public:
  explicit SpriteBatch(rhi::IRHI& rhi);
  ~SpriteBatch();
  SpriteBatch(const SpriteBatch&) = delete;
  SpriteBatch& operator=(const SpriteBatch&) = delete;

  bool Initialize();
  void Shutdown();

  std::uint16_t RegisterAtlas(rhi::Handle texture, rhi::Handle sampler);
  void BeginFrame();

  // 世界空间精灵：position 为世界坐标，quad 始终面向相机（billboard）。
  void AddWorldSprite(std::uint8_t layer, std::uint16_t atlas, const glm::vec3& position,
                      const glm::vec2& size, float rotationDeg, const glm::vec4& tint,
                      const glm::vec2& uvMin, const glm::vec2& uvMax);

  // 屏幕空间精灵：topLeft 为像素坐标（左上原点），depth 恒 0（§4.1）。
  void AddScreenSprite(std::uint8_t layer, std::uint16_t atlas, const glm::vec2& topLeft,
                       const glm::vec2& size, float rotationDeg, const glm::vec4& tint,
                       const glm::vec2& uvMin, const glm::vec2& uvMax);

  void FlushWorld(RenderQueue& queue, Renderer& renderer, const Camera3D& camera);
  void FlushScreen(RenderQueue& queue, Renderer& renderer, const rhi::Extent2D& extent);

  std::uint32_t WorldSpriteCount() const { return static_cast<std::uint32_t>(m_world.size()); }
  std::uint32_t ScreenSpriteCount() const { return static_cast<std::uint32_t>(m_screen.size()); }

 private:
  struct Sprite {
    glm::vec3 worldPosition{0.0f};
    glm::vec2 screenPosition{0.0f};
    glm::vec2 size{1.0f};
    float rotationDeg = 0.0f;
    glm::vec4 tint{1.0f};
    glm::vec2 uvMin{0.0f};
    glm::vec2 uvMax{1.0f};
    std::uint16_t atlas = 0;
    std::uint8_t layer = 0x60;
  };

  struct SpriteVertex {
    float clip[4];
    float uv[2];
    float tint[4];
  };
  static_assert(sizeof(SpriteVertex) == 40, "sprite vertex must match pipeline layout stride");

  struct AtlasRef {
    rhi::Handle texture = rhi::kInvalidHandle;
    rhi::Handle sampler = rhi::kInvalidHandle;
  };

  struct BatchBuffer {
    rhi::Handle vertexBuffer = rhi::kInvalidHandle;
    rhi::Handle indexBuffer = rhi::kInvalidHandle;
  };

  struct Run {
    std::uint32_t firstIndex = 0;
    std::uint32_t quadCount = 0;
    std::uint16_t atlas = 0;
    std::uint8_t layer = 0x60;
    std::uint32_t depth24 = 0;
  };

  bool CreateBatchBuffer(BatchBuffer* buffer);
  void BuildWorldQuad(std::vector<SpriteVertex>* vertices, const Sprite& sprite, const Camera3D& camera);
  void BuildScreenQuad(std::vector<SpriteVertex>* vertices, const Sprite& sprite, const rhi::Extent2D& extent) const;

  static constexpr std::uint32_t kMaxQuads = 4096;

  rhi::IRHI& m_rhi;
  std::vector<Sprite> m_world;
  std::vector<Sprite> m_screen;
  std::vector<AtlasRef> m_atlases;
  std::vector<SpriteVertex> m_worldVertices;
  std::vector<SpriteVertex> m_screenVertices;
  BatchBuffer m_worldBuffer;
  BatchBuffer m_screenBuffer;
  bool m_initialized = false;
};

}  // namespace stratum::render
