#pragma once
// §5.4 相机：P0 只有 Camera3D（世界空间 2D 复用同一 VP），屏幕 2D 走 SpriteBatch 的 NDC 计算。
#include <algorithm>
#include <cmath>

#include <glm/glm.hpp>
#include <glm/gtc/matrix_transform.hpp>

namespace stratum::render {

class Camera3D {
 public:
  void Configure(const glm::vec3& eye, const glm::vec3& target, float fovYDeg, float aspect, float nearZ,
                 float farZ) {
    m_eye = eye;
    m_fovYDeg = fovYDeg;
    m_aspect = aspect;
    m_near = nearZ;
    m_far = farZ;
    const glm::vec3 dir = glm::normalize(target - eye);
    m_pitchDeg = glm::degrees(std::asin(std::clamp(dir.y, -1.0f, 1.0f)));
    m_yawDeg = glm::degrees(std::atan2(dir.x, -dir.z));
  }

  void SetAspect(float aspect) { m_aspect = aspect > 0.0f ? aspect : 1.0f; }

  void Rotate(float yawDeltaDeg, float pitchDeltaDeg) {
    m_yawDeg += yawDeltaDeg;
    m_pitchDeg = std::clamp(m_pitchDeg + pitchDeltaDeg, -89.0f, 89.0f);
  }

  void Move(const glm::vec3& worldDelta) { m_eye += worldDelta; }

  glm::vec3 Forward() const {
    const float yaw = glm::radians(m_yawDeg);
    const float pitch = glm::radians(m_pitchDeg);
    const float cp = std::cos(pitch);
    return glm::normalize(glm::vec3(cp * std::sin(yaw), std::sin(pitch), -cp * std::cos(yaw)));
  }

  glm::vec3 Right() const { return glm::normalize(glm::cross(Forward(), glm::vec3(0.0f, 1.0f, 0.0f))); }

  glm::vec3 Up() const { return glm::normalize(glm::cross(Right(), Forward())); }

  glm::mat4 View() const { return glm::lookAt(m_eye, m_eye + Forward(), glm::vec3(0.0f, 1.0f, 0.0f)); }

  glm::mat4 Projection() const {
    return glm::perspective(glm::radians(m_fovYDeg), m_aspect, m_near, m_far);
  }

  glm::mat4 ViewProjection() const { return Projection() * View(); }

  const glm::vec3& Eye() const { return m_eye; }
  float Near() const { return m_near; }
  float Far() const { return m_far; }
  float YawDeg() const { return m_yawDeg; }
  float PitchDeg() const { return m_pitchDeg; }

 private:
  glm::vec3 m_eye{0.0f, 3.0f, 10.0f};
  float m_yawDeg = 0.0f;
  float m_pitchDeg = 0.0f;
  float m_fovYDeg = 60.0f;
  float m_aspect = 16.0f / 9.0f;
  float m_near = 0.1f;
  float m_far = 100.0f;
};

}  // namespace stratum::render
