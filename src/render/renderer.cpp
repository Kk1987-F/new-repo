// P0 管线与着色器：三套 pipeline（meshopaque / world sprite / screen sprite）。
#include "stratum/render/renderer.h"

#include <cstddef>
#include <cstdio>
#include <cstring>

#include <glm/gtc/type_ptr.hpp>

namespace stratum::render {
namespace {

constexpr char kMeshVertexShader[] = R"(#version 460 core
layout(location = 0) in vec3 aPos;
layout(location = 1) in vec3 aNormal;
layout(location = 2) in vec2 aUv;

layout(std140, binding = 0) uniform FrameBlock {
  mat4 uViewProj;
  vec4 uCameraPos;
  vec4 uLightDir[3];
  vec4 uLightColor[3];
  vec4 uAmbient;
};

layout(std140, binding = 1) uniform PushBlock {
  mat4 uModel;
  vec4 uBaseColor;
};

out vec3 vWorldPos;
out vec3 vNormal;
out vec2 vUv;

void main() {
  vec4 world = uModel * vec4(aPos, 1.0);
  vWorldPos = world.xyz;
  vNormal = mat3(uModel) * aNormal;
  vUv = aUv;
  gl_Position = uViewProj * world;
}
)";

constexpr char kMeshFragmentShader[] = R"(#version 460 core
in vec3 vWorldPos;
in vec3 vNormal;
in vec2 vUv;

layout(std140, binding = 0) uniform FrameBlock {
  mat4 uViewProj;
  vec4 uCameraPos;
  vec4 uLightDir[3];
  vec4 uLightColor[3];
  vec4 uAmbient;
};

layout(std140, binding = 1) uniform PushBlock {
  mat4 uModel;
  vec4 uBaseColor;
};

out vec4 oColor;

void main() {
  vec3 n = normalize(vNormal);
  vec3 v = normalize(uCameraPos.xyz - vWorldPos);
  vec3 color = uBaseColor.rgb * uAmbient.x;
  for (int i = 0; i < 3; ++i) {
    if (uLightColor[i].w <= 0.0) continue;
    vec3 l = normalize(uLightDir[i].xyz);
    float ndl = max(dot(n, l), 0.0);
    vec3 h = normalize(l + v);
    float spec = pow(max(dot(n, h), 0.0), 48.0) * 0.35 * ndl;
    color += uBaseColor.rgb * uLightColor[i].rgb * uLightColor[i].w * ndl;
    color += uLightColor[i].rgb * spec * uLightColor[i].w;
  }
  oColor = vec4(pow(color, vec3(1.0 / 2.2)), uBaseColor.a);
}
)";

constexpr char kSpriteVertexShader[] = R"(#version 460 core
layout(location = 0) in vec4 aPos;
layout(location = 1) in vec2 aUv;
layout(location = 2) in vec4 aTint;

out vec2 vUv;
out vec4 vTint;

void main() {
  vUv = aUv;
  vTint = aTint;
  gl_Position = aPos;
}
)";

constexpr char kSpriteFragmentShader[] = R"(#version 460 core
in vec2 vUv;
in vec4 vTint;

uniform sampler2D uTex;

out vec4 oColor;

void main() {
  oColor = texture(uTex, vUv) * vTint;
}
)";

}  // namespace

Renderer::Renderer(rhi::IRHI& rhi) : m_rhi(rhi) {}

Renderer::~Renderer() { Shutdown(); }

rhi::Handle Renderer::CreateShaderStage(rhi::ShaderStage stage, const char* code, const char* debugName) const {
  rhi::ShaderDesc desc;
  desc.stage = stage;
  desc.encoding = rhi::ShaderEncoding::GLSL_Text;
  desc.code = code;
  desc.codeSize = std::strlen(code);
  desc.debugName = debugName;
  return m_rhi.CreateShader(desc);
}

rhi::Handle Renderer::CreatePipeline(const rhi::PipelineDesc& desc) const {
  return m_rhi.CreatePipeline(desc);
}

bool Renderer::Initialize() {
  if (m_initialized) return true;

  const rhi::Handle meshVs =
      CreateShaderStage(rhi::ShaderStage::Vertex, kMeshVertexShader, "mesh.vs");
  const rhi::Handle meshFs =
      CreateShaderStage(rhi::ShaderStage::Fragment, kMeshFragmentShader, "mesh.fs");
  const rhi::Handle spriteVs =
      CreateShaderStage(rhi::ShaderStage::Vertex, kSpriteVertexShader, "sprite.vs");
  const rhi::Handle spriteFs =
      CreateShaderStage(rhi::ShaderStage::Fragment, kSpriteFragmentShader, "sprite.fs");
  if (meshVs == rhi::kInvalidHandle || meshFs == rhi::kInvalidHandle || spriteVs == rhi::kInvalidHandle ||
      spriteFs == rhi::kInvalidHandle) {
    std::fprintf(stderr, "stratum: shader 创建失败\n");
    return false;
  }

  rhi::PipelineDesc desc;
  desc.vertexShader = meshVs;
  desc.fragmentShader = meshFs;
  desc.layout.stride = static_cast<std::uint32_t>(sizeof(asset::Vertex));
  desc.layout.count = 3;
  desc.layout.attrs[0] = {0, 3, false, static_cast<std::uint32_t>(offsetof(asset::Vertex, position))};
  desc.layout.attrs[1] = {1, 3, false, static_cast<std::uint32_t>(offsetof(asset::Vertex, normal))};
  desc.layout.attrs[2] = {2, 2, false, static_cast<std::uint32_t>(offsetof(asset::Vertex, uv))};
  desc.depthTest = rhi::CompareOp::Less;
  desc.depthWrite = true;
  desc.blend = rhi::BlendMode::Opaque;
  desc.cull = rhi::CullMode::Back;
  desc.topology = rhi::Topology::TriangleList;
  desc.debugName = "pipeline.mesh";
  m_meshPipeline = CreatePipeline(desc);

  rhi::PipelineDesc spriteDesc;
  spriteDesc.vertexShader = spriteVs;
  spriteDesc.fragmentShader = spriteFs;
  spriteDesc.layout.stride = 40;  // vec4 clip + vec2 uv + vec4 tint
  spriteDesc.layout.count = 3;
  spriteDesc.layout.attrs[0] = {0, 4, false, 0};
  spriteDesc.layout.attrs[1] = {1, 2, false, 16};
  spriteDesc.layout.attrs[2] = {2, 4, false, 24};
  spriteDesc.depthTest = rhi::CompareOp::Less;
  spriteDesc.depthWrite = false;
  spriteDesc.blend = rhi::BlendMode::Alpha;
  spriteDesc.cull = rhi::CullMode::None;
  spriteDesc.topology = rhi::Topology::TriangleList;
  spriteDesc.debugName = "pipeline.sprite.world";
  m_spriteWorldPipeline = CreatePipeline(spriteDesc);

  spriteDesc.depthTest = rhi::CompareOp::Always;
  spriteDesc.depthWrite = false;
  spriteDesc.debugName = "pipeline.sprite.screen";
  m_spriteScreenPipeline = CreatePipeline(spriteDesc);

  const bool ok = m_meshPipeline != rhi::kInvalidHandle && m_spriteWorldPipeline != rhi::kInvalidHandle &&
                  m_spriteScreenPipeline != rhi::kInvalidHandle;
  if (!ok) {
    std::fprintf(stderr, "stratum: pipeline 创建失败\n");
    return false;
  }

  // 链接完成后即可释放 shader 对象（GL 允许；句柄校验仍覆盖错误 kind）。
  m_rhi.Destroy(meshVs);
  m_rhi.Destroy(meshFs);
  m_rhi.Destroy(spriteVs);
  m_rhi.Destroy(spriteFs);
  m_initialized = true;
  return true;
}

void Renderer::Shutdown() {
  if (!m_initialized) {
    m_initialized = false;
    return;
  }
  if (m_meshPipeline != rhi::kInvalidHandle) m_rhi.Destroy(m_meshPipeline);
  if (m_spriteWorldPipeline != rhi::kInvalidHandle) m_rhi.Destroy(m_spriteWorldPipeline);
  if (m_spriteScreenPipeline != rhi::kInvalidHandle) m_rhi.Destroy(m_spriteScreenPipeline);
  m_meshPipeline = rhi::kInvalidHandle;
  m_spriteWorldPipeline = rhi::kInvalidHandle;
  m_spriteScreenPipeline = rhi::kInvalidHandle;
  m_initialized = false;
}

GpuMesh Renderer::UploadMesh(const asset::Mesh& mesh) {
  GpuMesh gpu;
  gpu.bounds = mesh.bounds;
  for (const asset::SubMesh& subMesh : mesh.subMeshes) gpu.subMeshColors.push_back(subMesh.baseColor);
  if (mesh.vertices.empty() || mesh.indices.empty()) return gpu;

  rhi::BufferDesc vbDesc;
  vbDesc.size = static_cast<std::uint64_t>(mesh.vertices.size() * sizeof(asset::Vertex));
  vbDesc.usage = rhi::BufferUsage::Vertex;
  vbDesc.memory = rhi::MemoryUsage::GpuOnly;
  vbDesc.debugName = "mesh.vb";
  gpu.vertexBuffer = m_rhi.CreateBuffer(vbDesc);
  m_rhi.WriteBuffer(gpu.vertexBuffer, 0, mesh.vertices.data(), vbDesc.size);

  rhi::BufferDesc ibDesc;
  ibDesc.size = static_cast<std::uint64_t>(mesh.indices.size() * sizeof(std::uint32_t));
  ibDesc.usage = rhi::BufferUsage::Index;
  ibDesc.memory = rhi::MemoryUsage::GpuOnly;
  ibDesc.debugName = "mesh.ib";
  gpu.indexBuffer = m_rhi.CreateBuffer(ibDesc);
  m_rhi.WriteBuffer(gpu.indexBuffer, 0, mesh.indices.data(), ibDesc.size);
  return gpu;
}

void Renderer::UploadFrameConstants(rhi::Handle cmd, const Camera3D& camera,
                                    const Lighting& lighting) const {
  rhi::FrameConstants constants{};
  const glm::mat4 viewProjection = camera.ViewProjection();
  std::memcpy(constants.viewProj, glm::value_ptr(viewProjection), sizeof(constants.viewProj));
  const glm::vec3 eye = camera.Eye();
  constants.cameraPos[0] = eye.x;
  constants.cameraPos[1] = eye.y;
  constants.cameraPos[2] = eye.z;
  const std::uint32_t count = lighting.count < 3 ? lighting.count : 3;
  for (std::uint32_t i = 0; i < count; ++i) {
    const DirectionalLight& light = lighting.lights[i];
    const glm::vec3 toLight = glm::normalize(-light.direction);
    constants.lightDir[i][0] = toLight.x;
    constants.lightDir[i][1] = toLight.y;
    constants.lightDir[i][2] = toLight.z;
    constants.lightColor[i][0] = light.color.r;
    constants.lightColor[i][1] = light.color.g;
    constants.lightColor[i][2] = light.color.b;
    constants.lightColor[i][3] = light.intensity;
  }
  constants.ambient[0] = lighting.ambient;
  m_rhi.SetFrameConstants(cmd, &constants, static_cast<std::uint32_t>(sizeof(constants)));
}

}  // namespace stratum::render
