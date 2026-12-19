#pragma once
// 网格 CPU 表示：glTF 装载结果，资产层不依赖任何图形 API。
#include <cstdint>
#include <vector>

#include <glm/glm.hpp>

namespace stratum::asset {

struct Vertex {
  glm::vec3 position{0.0f};
  glm::vec3 normal{0.0f, 1.0f, 0.0f};
  glm::vec2 uv{0.0f};
};

struct SubMesh {
  std::uint32_t firstIndex = 0;
  std::uint32_t indexCount = 0;
  glm::vec4 baseColor{1.0f};
};

struct Aabb {
  glm::vec3 min{0.0f};
  glm::vec3 max{0.0f};
  glm::vec3 Center() const { return (min + max) * 0.5f; }
};

struct Mesh {
  std::vector<Vertex> vertices;
  std::vector<std::uint32_t> indices;
  std::vector<SubMesh> subMeshes;
  Aabb bounds{};

  void ComputeBounds() {
    if (vertices.empty()) return;
    bounds.min = vertices[0].position;
    bounds.max = vertices[0].position;
    for (const Vertex& v : vertices) {
      bounds.min = glm::min(bounds.min, v.position);
      bounds.max = glm::max(bounds.max, v.position);
    }
  }
};

}  // namespace stratum::asset
