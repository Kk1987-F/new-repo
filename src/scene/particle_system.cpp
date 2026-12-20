#include "stratum/scene/particle_system.h"

#include <algorithm>
#include <cmath>

namespace stratum::scene {

ParticleSystem::ParticleSystem(std::uint32_t seed) : m_rng(seed) { m_particles.resize(m_params.maxParticles); }

float ParticleSystem::Random(float minValue, float maxValue) {
  std::uniform_real_distribution<float> dist(minValue, maxValue);
  return dist(m_rng);
}

void ParticleSystem::Clear() {
  m_alive = 0;
  m_emitAccumulator = 0.0f;
}

void ParticleSystem::Emit(std::uint32_t count) {
  for (std::uint32_t i = 0; i < count; ++i) {
    if (m_alive >= m_particles.size()) return;
    Particle& p = m_particles[m_alive++];
    p.position = m_params.origin + glm::vec3(Random(-m_params.spread, m_params.spread),
                                             Random(-m_params.spread, m_params.spread) * 0.3f,
                                             Random(-m_params.spread, m_params.spread));
    // 向上半球随机方向。
    const float angle = Random(0.0f, 6.2831853f);
    const float up = Random(0.4f, 1.0f);
    const float radial = std::sqrt(std::max(0.0f, 1.0f - up * up));
    const float speed = Random(m_params.speedMin, m_params.speedMax);
    p.velocity = glm::vec3(std::cos(angle) * radial, up, std::sin(angle) * radial) * speed;
    p.maxLife = Random(m_params.lifeMin, m_params.lifeMax);
    p.life = p.maxLife;
    p.size = Random(m_params.sizeMin, m_params.sizeMax);
  }
}

void ParticleSystem::Update(float dt) {
  if (dt <= 0.0f) return;
  // 发射。
  m_emitAccumulator += m_params.emitRate * dt;
  const std::uint32_t emitCount = static_cast<std::uint32_t>(m_emitAccumulator);
  if (emitCount > 0) {
    m_emitAccumulator -= static_cast<float>(emitCount);
    Emit(emitCount);
  }
  // 积分 + 生命衰减 + swap-remove 回收。
  for (std::size_t i = 0; i < m_alive;) {
    Particle& p = m_particles[i];
    p.velocity.y += m_params.gravity * dt;
    p.velocity *= m_params.damping;
    p.position += p.velocity * dt;
    p.life -= dt;
    if (p.life <= 0.0f) {
      m_particles[i] = m_particles[m_alive - 1];
      --m_alive;
      continue;
    }
    ++i;
  }
}

void ParticleSystem::Render(render::SpriteBatch& sprites, std::uint8_t layer, std::uint16_t atlas,
                            const glm::vec2& uvMin, const glm::vec2& uvMax) const {
  for (std::size_t i = 0; i < m_alive; ++i) {
    const Particle& p = m_particles[i];
    const float t = p.maxLife > 0.0f ? p.life / p.maxLife : 0.0f;  // 1=新生 0=消亡
    const glm::vec4 color = m_params.colorB + (m_params.colorA - m_params.colorB) * t;
    const float size = p.size * (0.4f + 0.6f * t);
    const float rotationDeg = (1.0f - t) * 180.0f;
    sprites.AddWorldSprite(layer, atlas, p.position, {size, size}, rotationDeg, color, uvMin, uvMax);
  }
}

}  // namespace stratum::scene
