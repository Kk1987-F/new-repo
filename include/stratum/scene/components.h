#pragma once
// §7：P1 组件。Transform 是世界矩阵的唯一来源；Spin 仅用于固定步长插值演示。
#include <cstdint>
#include <string>

#include <glm/glm.hpp>
#include <glm/gtc/matrix_transform.hpp>

#include "stratum/render/renderer.h"

namespace stratum::scene {

struct Name {
  std::string value;
};

struct Transform {
  glm::vec3 position{0.0f};
  float rotationYDeg = 0.0f;
  glm::vec3 scale{1.0f};

  glm::mat4 Matrix() const {
    glm::mat4 model = glm::translate(glm::mat4(1.0f), position);
    model = glm::rotate(model, glm::radians(rotationYDeg), glm::vec3(0.0f, 1.0f, 0.0f));
    return glm::scale(model, scale);
  }
};

struct Spin {
  float degreesPerSecond = 0.0f;
  float previousDeg = 0.0f;
  float currentDeg = 0.0f;
};

struct MeshRenderer {
  stratum::asset::Mesh mesh;
  stratum::render::GpuMesh gpu;
  std::string sourceGltf;
};

struct SpriteRenderer {
  glm::vec2 size{1.0f, 1.0f};
  float rotationDeg = 0.0f;
  glm::vec4 tint{1.0f};
  glm::vec2 uvMin{0.0f, 0.0f};
  glm::vec2 uvMax{1.0f, 1.0f};
  std::uint16_t atlas = 0;
  std::uint8_t layer = 0x60;  // §4.3：默认透明世界 2D
  bool worldSpace = true;
};

}  // namespace stratum::scene
