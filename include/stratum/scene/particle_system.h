#pragma once
// 引擎系统扩展：CPU 粒子系统。发射 → 重力/阻尼积分 → 生命衰减 → SpriteBatch 渲染。
// 固定随机种子 + 固定步长时结果可复现（Null/GL/Vulkan 顶点数一致）。
#include <cstdint>
#include <random>
#include <vector>

#include <glm/glm.hpp>

#include "stratum/render/sprite_batch.h"

namespace stratum::scene {

struct ParticleParams {
  float emitRate = 120.0f;  // 每秒发射数
  float speedMin = 1.2f;
  float speedMax = 3.2f;
  float lifeMin = 0.8f;
  float lifeMax = 2.2f;
  float gravity = -3.5f;    // y 方向加速度
  float damping = 0.985f;   // 速度阻尼（每次 Update）
  float sizeMin = 0.08f;
  float sizeMax = 0.22f;
  float spread = 0.35f;     // 发射位置随机半径
  glm::vec3 origin{0.0f, 2.0f, 4.0f};  // 默认在 scene01 相机与山丘之间，避免被遮挡
  glm::vec4 colorA{1.0f, 0.85f, 0.35f, 1.0f};  // 出生色
  glm::vec4 colorB{1.0f, 0.25f, 0.08f, 0.0f};  // 消亡色（alpha 衰减到 0）
  std::uint32_t maxParticles = 2048;
};

class ParticleSystem {
 public:
  explicit ParticleSystem(std::uint32_t seed = 0xC0FFEEu);

  const ParticleParams& Params() const { return m_params; }
  ParticleParams& MutableParams() { return m_params; }
  void SetParams(const ParticleParams& params) { m_params = params; }

  void Update(float dt);
  void Emit(std::uint32_t count);
  void Clear();
  std::size_t AliveCount() const { return m_alive; }

  // 用世界空间 sprite 绘制（调用者提供图集与白色像素 UV，与 DebugDraw 同一套）。
  void Render(render::SpriteBatch& sprites, std::uint8_t layer, std::uint16_t atlas,
              const glm::vec2& uvMin, const glm::vec2& uvMax) const;

 private:
  struct Particle {
    glm::vec3 position{0.0f};
    glm::vec3 velocity{0.0f};
    float life = 0.0f;
    float maxLife = 1.0f;
    float size = 0.1f;
  };
  float Random(float minValue, float maxValue);

  ParticleParams m_params;
  std::vector<Particle> m_particles;
  std::size_t m_alive = 0;
  float m_emitAccumulator = 0.0f;
  std::mt19937 m_rng;
};

}  // namespace stratum::scene
