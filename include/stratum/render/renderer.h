#pragma once
// §7：Renderer 持有 IRHI，负责 pass 组织、pipeline cache、viewport 与帧常量上传。
#include <cstdint>
#include <vector>

#include <glm/glm.hpp>

#include "stratum/asset/mesh.h"
#include "stratum/render/camera.h"
#include "stratum/rhi/irhi.h"

namespace stratum::render {

struct DirectionalLight {
  glm::vec3 direction{-0.45f, -1.0f, -0.35f};  // 光线的传播方向
  glm::vec3 color{1.0f, 0.96f, 0.9f};
  float intensity = 1.0f;
};

// P1：最多 3 盏方向光 + 全局环境项（与 FrameConstants 的 std140 布局一致）。
struct Lighting {
  DirectionalLight lights[3]{};
  std::uint32_t count = 0;
  float ambient = 0.18f;
};

// 一次上传的 GPU 网格：VB/IB + 每个 primitive 的材质基色。
struct GpuMesh {
  rhi::Handle vertexBuffer = rhi::kInvalidHandle;
  rhi::Handle indexBuffer = rhi::kInvalidHandle;
  std::vector<glm::vec4> subMeshColors;
  asset::Aabb bounds{};
};

class Renderer {
 public:
  explicit Renderer(rhi::IRHI& rhi);
  ~Renderer();
  Renderer(const Renderer&) = delete;
  Renderer& operator=(const Renderer&) = delete;

  bool Initialize();
  void Shutdown();

  GpuMesh UploadMesh(const asset::Mesh& mesh);
  void UploadFrameConstants(rhi::Handle cmd, const Camera3D& camera, const Lighting& lighting) const;

  rhi::Handle MeshPipeline() const { return m_meshPipeline; }
  rhi::Handle SpriteWorldPipeline() const { return m_spriteWorldPipeline; }
  rhi::Handle SpriteScreenPipeline() const { return m_spriteScreenPipeline; }

  rhi::Handle CreateShaderStage(rhi::ShaderStage stage, const char* code, const char* debugName) const;
  rhi::Handle CreatePipeline(const rhi::PipelineDesc& desc) const;

  static constexpr std::uint16_t kMeshMaterial = 0;  // pipeline cache 插入序号（§4.3）

 private:
  rhi::IRHI& m_rhi;
  rhi::Handle m_meshPipeline = rhi::kInvalidHandle;
  rhi::Handle m_spriteWorldPipeline = rhi::kInvalidHandle;
  rhi::Handle m_spriteScreenPipeline = rhi::kInvalidHandle;
  bool m_initialized = false;
};

}  // namespace stratum::render
