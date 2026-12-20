#pragma once
// P1 场景文档：编辑器 Save/Load 与 round-trip 的唯一数据模型（与 entt 解耦）。
#include <cstdint>
#include <string>
#include <vector>

#include <glm/glm.hpp>

namespace stratum::scene {

struct CameraDesc {
  glm::vec3 position{0.0f, 3.6f, 12.0f};
  glm::vec3 target{0.0f, 1.2f, -6.0f};
  float fovY = 55.0f;
  float nearZ = 0.1f;
  float farZ = 100.0f;
  float moveSpeed = 5.0f;
};

struct LightDesc {
  glm::vec3 direction{-0.45f, -1.0f, -0.35f};
  glm::vec3 color{1.0f, 0.96f, 0.9f};
  float intensity = 1.0f;
  float ambient = 0.18f;
};

struct MeshInstanceDesc {
  std::string gltf;
  glm::vec3 position{0.0f};
  float rotationY = 0.0f;
  glm::vec3 scale{1.0f};
};

struct SpriteFieldDesc {
  std::uint32_t count = 0;
  std::uint32_t columns = 16;
  std::uint32_t atlasColumns = 4;
  std::uint32_t atlasRows = 4;
  glm::vec3 origin{-4.8f, 0.2f, -7.2f};
  glm::vec2 spacing{0.62f, 0.36f};
  glm::vec2 size{0.56f, 0.32f};
  float alpha = 0.86f;
  float spinDegreesPerSecond = 0.0f;  // P1：固定步长插值演示；0 = 静止
};

// P2 场景序列化增强：显式 sprite 实例。非空时优先于 sprites 参数场，
// 使编辑器对单个 sprite 的位置/尺寸/着色/UV/layer/旋转修改可持久化；老场景文件无此键，行为不变。
struct SpriteInstanceDesc {
  std::string name;
  glm::vec3 position{0.0f};
  glm::vec2 size{0.5f, 0.5f};
  float rotationDeg = 0.0f;
  glm::vec4 tint{1.0f};
  glm::vec2 uvMin{0.0f, 0.0f};
  glm::vec2 uvMax{1.0f, 1.0f};
  std::uint32_t layer = 96;  // rhi::layer::kTransparentWorld2D
  float spinDegreesPerSecond = 0.0f;
};

struct SceneDocument {
  CameraDesc camera;
  std::vector<LightDesc> lights;
  std::vector<MeshInstanceDesc> meshes;
  SpriteFieldDesc sprites;
  std::vector<SpriteInstanceDesc> spriteInstances;
  std::string hudText;
  std::string version = "1.0";
};

bool LoadSceneDocument(const std::string& path, SceneDocument* out, std::string* error);
bool SaveSceneDocument(const std::string& path, const SceneDocument& document, std::string* error);

}  // namespace stratum::scene
