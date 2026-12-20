// P1 后处理：4 个全屏 pass。走 IRHI，不绕过 RHI 抽象。
#include "stratum/render/post_process.h"

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstring>

namespace stratum::render {
namespace {

constexpr char kFullscreenVertexShader[] = R"(#version 460 core
layout(location = 0) in vec2 aPos;
layout(location = 1) in vec2 aUv;

out vec2 vUv;

void main() {
  vUv = aUv;
  gl_Position = vec4(aPos, 0.0, 1.0);
}
)";

constexpr char kBrightFragmentShader[] = R"(#version 460 core
in vec2 vUv;
uniform sampler2D uTex;
out vec4 oColor;

layout(std140, binding = 1) uniform PushBlock {
  vec4 params0;  // x=bloomThreshold y=bloomIntensity z=exposure w=fxaa
};

void main() {
  vec3 c = texture(uTex, vUv).rgb;
  float l = max(max(c.r, c.g), c.b);
  float w = max(l - params0.x, 0.0) / max(l, 1e-4);
  oColor = vec4(c * w, 1.0);
}
)";

// P2 后处理增强：可分离高斯模糊（9-tap 等效，线性采样 5 次），params1.xy 为 texel 方向。
constexpr char kBlurFragmentShader[] = R"(#version 460 core
in vec2 vUv;
uniform sampler2D uTex;
out vec4 oColor;

layout(std140, binding = 1) uniform PushBlock {
  vec4 params0;
  vec4 params1;  // xy = 模糊方向：(1,0) 水平 / (0,1) 垂直
};

void main() {
  vec2 texel = params1.xy / vec2(textureSize(uTex, 0));
  vec3 c = texture(uTex, vUv).rgb * 0.227027;
  c += texture(uTex, vUv + texel * 1.384615).rgb * 0.316216;
  c += texture(uTex, vUv - texel * 1.384615).rgb * 0.316216;
  c += texture(uTex, vUv + texel * 3.230769).rgb * 0.070270;
  c += texture(uTex, vUv - texel * 3.230769).rgb * 0.070270;
  oColor = vec4(c, 1.0);
}
)";

constexpr char kTonemapFragmentShader[] = R"(#version 460 core
in vec2 vUv;
uniform sampler2D uTex;
out vec4 oColor;

layout(std140, binding = 1) uniform PushBlock {
  vec4 params0;
};

vec3 aces(vec3 x) {
  return clamp((x * (2.51 * x + 0.03)) / (x * (2.43 * x + 0.59) + 0.14), 0.0, 1.0);
}

void main() {
  oColor = vec4(aces(texture(uTex, vUv).rgb * params0.z), 1.0);
}
)";

constexpr char kBloomAddFragmentShader[] = R"(#version 460 core
in vec2 vUv;
uniform sampler2D uTex;
out vec4 oColor;

layout(std140, binding = 1) uniform PushBlock {
  vec4 params0;
};

void main() {
  oColor = vec4(texture(uTex, vUv).rgb * params0.y, 1.0);
}
)";

constexpr char kFxaaFragmentShader[] = R"(#version 460 core
in vec2 vUv;
uniform sampler2D uTex;
out vec4 oColor;

layout(std140, binding = 1) uniform PushBlock {
  vec4 params0;
};

float luma(vec3 c) { return dot(c, vec3(0.299, 0.587, 0.114)); }

void main() {
  vec2 texel = 1.0 / vec2(textureSize(uTex, 0));
  vec3 rgbM = texture(uTex, vUv).rgb;
  if (params0.w < 0.5) {  // FXAA 关闭：最后一 pass 退化为直出，pass/draw 数不变
    oColor = vec4(rgbM, 1.0);
    return;
  }
  vec3 rgbNW = texture(uTex, vUv + vec2(-1.0, -1.0) * texel).rgb;
  vec3 rgbNE = texture(uTex, vUv + vec2(1.0, -1.0) * texel).rgb;
  vec3 rgbSW = texture(uTex, vUv + vec2(-1.0, 1.0) * texel).rgb;
  vec3 rgbSE = texture(uTex, vUv + vec2(1.0, 1.0) * texel).rgb;
  float lM = luma(rgbM);
  float lNW = luma(rgbNW);
  float lNE = luma(rgbNE);
  float lSW = luma(rgbSW);
  float lSE = luma(rgbSE);
  float lMin = min(lM, min(min(lNW, lNE), min(lSW, lSE)));
  float lMax = max(lM, max(max(lNW, lNE), max(lSW, lSE)));
  if (lMax - lMin < max(0.0312, lMax * 0.125)) {
    oColor = vec4(rgbM, 1.0);
    return;
  }
  vec2 dir = vec2(-((lNW + lNE) - (lSW + lSE)), ((lNW + lSW) - (lNE + lSE)));
  float dirReduce = max((lNW + lNE + lSW + lSE) * 0.25 * 0.125, 1.0 / 128.0);
  float rcpDirMin = 1.0 / (min(abs(dir.x), abs(dir.y)) + dirReduce);
  dir = clamp(dir * rcpDirMin, vec2(-8.0), vec2(8.0)) * texel;
  vec3 rgbA = 0.5 * (texture(uTex, vUv + dir * (1.0 / 3.0 - 0.5)).rgb +
                     texture(uTex, vUv + dir * (2.0 / 3.0 - 0.5)).rgb);
  vec3 rgbB = rgbA * 0.5 + 0.25 * (texture(uTex, vUv - dir * 0.5).rgb + texture(uTex, vUv + dir * 0.5).rgb);
  float lB = luma(rgbB);
  oColor = vec4((lB < lMin || lB > lMax) ? rgbA : rgbB, 1.0);
}
)";

struct FullscreenVertex {
  float pos[2];
  float uv[2];
};

rhi::Handle CreateShaderStage(rhi::IRHI& rhi, rhi::ShaderStage stage, const char* code, const char* name) {
  rhi::ShaderDesc desc;
  desc.stage = stage;
  desc.encoding = rhi::ShaderEncoding::GLSL_Text;
  desc.code = code;
  desc.codeSize = std::strlen(code);
  desc.debugName = name;
  return rhi.CreateShader(desc);
}

}  // namespace

PostProcess::PostProcess(rhi::IRHI& rhi) : m_rhi(rhi) {}

PostProcess::~PostProcess() { Shutdown(); }

bool PostProcess::Initialize(rhi::Extent2D extent) {
  Shutdown();
  m_extent = extent;
  m_initialized = CreateResources();
  return m_initialized;
}

void PostProcess::Shutdown() {
  DestroyResources();
  m_initialized = false;
}

bool PostProcess::Resize(rhi::Extent2D extent) {
  if (extent.width == m_extent.width && extent.height == m_extent.height) return m_initialized;
  return Initialize(extent);
}

rhi::Handle PostProcess::BuildPipeline(const char* fragmentShader, rhi::BlendMode blend,
                                       const char* debugName) {
  const rhi::Handle vs = CreateShaderStage(m_rhi, rhi::ShaderStage::Vertex, kFullscreenVertexShader, "post.vs");
  const rhi::Handle fs = CreateShaderStage(m_rhi, rhi::ShaderStage::Fragment, fragmentShader, debugName);
  if (vs == rhi::kInvalidHandle || fs == rhi::kInvalidHandle) return rhi::kInvalidHandle;
  rhi::PipelineDesc desc;
  desc.vertexShader = vs;
  desc.fragmentShader = fs;
  desc.layout.stride = static_cast<std::uint32_t>(sizeof(FullscreenVertex));
  desc.layout.count = 2;
  desc.layout.attrs[0] = {0, 2, false, 0};
  desc.layout.attrs[1] = {1, 2, false, 8};
  desc.depthTest = rhi::CompareOp::Always;
  desc.depthWrite = false;
  desc.blend = blend;
  desc.cull = rhi::CullMode::None;
  desc.topology = rhi::Topology::TriangleList;
  desc.debugName = debugName;
  const rhi::Handle pipeline = m_rhi.CreatePipeline(desc);
  m_rhi.Destroy(vs);
  m_rhi.Destroy(fs);
  return pipeline;
}

bool PostProcess::CreateResources() {
  if (m_extent.width == 0 || m_extent.height == 0) return false;

  rhi::TextureDesc colorDesc;
  colorDesc.size = m_extent;
  colorDesc.format = rhi::TextureFormat::RGBA8_UNorm;
  colorDesc.pixels = nullptr;
  colorDesc.debugName = "post.scene";
  m_sceneColor = m_rhi.CreateTexture(colorDesc);

  colorDesc.size = {std::max(1u, m_extent.width / 4u), std::max(1u, m_extent.height / 4u)};
  colorDesc.debugName = "post.bloom";
  m_bloom = m_rhi.CreateTexture(colorDesc);
  colorDesc.debugName = "post.bloom.blur";
  m_bloomBlur = m_rhi.CreateTexture(colorDesc);

  colorDesc.size = m_extent;
  colorDesc.debugName = "post.ldr";
  m_ldr = m_rhi.CreateTexture(colorDesc);

  rhi::SamplerDesc samplerDesc;
  samplerDesc.linear = true;
  samplerDesc.repeat = false;
  m_sampler = m_rhi.CreateSampler(samplerDesc);

  const FullscreenVertex vertices[3] = {
      {{-1.0f, -1.0f}, {0.0f, 0.0f}},
      {{3.0f, -1.0f}, {2.0f, 0.0f}},
      {{-1.0f, 3.0f}, {0.0f, 2.0f}},
  };
  rhi::BufferDesc vbDesc;
  vbDesc.size = sizeof(vertices);
  vbDesc.usage = rhi::BufferUsage::Vertex;
  vbDesc.memory = rhi::MemoryUsage::CpuVisible;
  vbDesc.debugName = "post.vb";
  m_vertexBuffer = m_rhi.CreateBuffer(vbDesc);
  m_rhi.WriteBuffer(m_vertexBuffer, 0, vertices, sizeof(vertices));

  const std::uint32_t indices[3] = {0, 1, 2};
  rhi::BufferDesc ibDesc;
  ibDesc.size = sizeof(indices);
  ibDesc.usage = rhi::BufferUsage::Index;
  ibDesc.memory = rhi::MemoryUsage::GpuOnly;
  ibDesc.debugName = "post.ib";
  m_indexBuffer = m_rhi.CreateBuffer(ibDesc);
  m_rhi.WriteBuffer(m_indexBuffer, 0, indices, sizeof(indices));

  m_brightPipeline = BuildPipeline(kBrightFragmentShader, rhi::BlendMode::Opaque, "pipeline.post.bright");
  m_blurPipeline = BuildPipeline(kBlurFragmentShader, rhi::BlendMode::Opaque, "pipeline.post.blur");
  m_tonemapPipeline = BuildPipeline(kTonemapFragmentShader, rhi::BlendMode::Opaque, "pipeline.post.tonemap");
  m_bloomAddPipeline = BuildPipeline(kBloomAddFragmentShader, rhi::BlendMode::Add, "pipeline.post.bloomadd");
  m_fxaaPipeline = BuildPipeline(kFxaaFragmentShader, rhi::BlendMode::Opaque, "pipeline.post.fxaa");

  const bool ok = m_sceneColor != rhi::kInvalidHandle && m_bloom != rhi::kInvalidHandle &&
                  m_bloomBlur != rhi::kInvalidHandle && m_ldr != rhi::kInvalidHandle &&
                  m_sampler != rhi::kInvalidHandle && m_vertexBuffer != rhi::kInvalidHandle &&
                  m_indexBuffer != rhi::kInvalidHandle && m_brightPipeline != rhi::kInvalidHandle &&
                  m_blurPipeline != rhi::kInvalidHandle && m_tonemapPipeline != rhi::kInvalidHandle &&
                  m_bloomAddPipeline != rhi::kInvalidHandle && m_fxaaPipeline != rhi::kInvalidHandle;
  if (!ok) {
    std::fprintf(stderr, "stratum: 后处理资源创建失败\n");
    DestroyResources();
  }
  return ok;
}

void PostProcess::DestroyResources() {
  const rhi::Handle pipelines[] = {m_brightPipeline, m_blurPipeline, m_tonemapPipeline, m_bloomAddPipeline,
                                   m_fxaaPipeline};
  for (const rhi::Handle pipeline : pipelines) {
    if (pipeline != rhi::kInvalidHandle) m_rhi.Destroy(pipeline);
  }
  m_brightPipeline = rhi::kInvalidHandle;
  m_blurPipeline = rhi::kInvalidHandle;
  m_tonemapPipeline = rhi::kInvalidHandle;
  m_bloomAddPipeline = rhi::kInvalidHandle;
  m_fxaaPipeline = rhi::kInvalidHandle;
  if (m_vertexBuffer != rhi::kInvalidHandle) m_rhi.Destroy(m_vertexBuffer);
  if (m_indexBuffer != rhi::kInvalidHandle) m_rhi.Destroy(m_indexBuffer);
  if (m_sampler != rhi::kInvalidHandle) m_rhi.Destroy(m_sampler);
  if (m_sceneColor != rhi::kInvalidHandle) m_rhi.Destroy(m_sceneColor);
  if (m_bloom != rhi::kInvalidHandle) m_rhi.Destroy(m_bloom);
  if (m_bloomBlur != rhi::kInvalidHandle) m_rhi.Destroy(m_bloomBlur);
  if (m_ldr != rhi::kInvalidHandle) m_rhi.Destroy(m_ldr);
  m_vertexBuffer = rhi::kInvalidHandle;
  m_indexBuffer = rhi::kInvalidHandle;
  m_sampler = rhi::kInvalidHandle;
  m_sceneColor = rhi::kInvalidHandle;
  m_bloom = rhi::kInvalidHandle;
  m_bloomBlur = rhi::kInvalidHandle;
  m_ldr = rhi::kInvalidHandle;
}

void PostProcess::Render(rhi::Handle cmd) {
  if (!m_initialized) return;
  const rhi::Extent2D bloomExtent{std::max(1u, m_extent.width / 4u), std::max(1u, m_extent.height / 4u)};

  // 与片元着色器的 PushBlock 对应：params0 = (阈值, 强度, 曝光, FXAA)，params1 = 模糊方向。
  const float params0[4] = {m_params.bloomThreshold, m_params.bloomIntensity, m_params.exposure,
                            m_params.fxaa ? 1.0f : 0.0f};
  const auto drawFullscreen = [&](rhi::Handle pipeline, rhi::Handle texture, float dirX = 0.0f,
                                  float dirY = 0.0f) {
    const float block[8] = {params0[0], params0[1], params0[2], params0[3], dirX, dirY, 0.0f, 0.0f};
    m_rhi.BindPipeline(cmd, pipeline);
    m_rhi.BindVertexBuffer(cmd, m_vertexBuffer);
    m_rhi.BindTexture(cmd, texture, m_sampler);
    m_rhi.SetPushConstants(cmd, block, sizeof(block));
    rhi::DrawIndexedDesc draw;
    draw.indexBuffer = m_indexBuffer;
    draw.indexCount = 3;
    draw.firstIndex = 0;
    m_rhi.DrawIndexed(cmd, draw);
  };
  const auto beginPass = [&](rhi::Handle target, bool clear) {
    rhi::RenderPassDesc pass;
    pass.colorTarget = target;
    pass.clearColor = clear;
    pass.clearColorValue[0] = 0.0f;
    pass.clearColorValue[1] = 0.0f;
    pass.clearColorValue[2] = 0.0f;
    pass.clearColorValue[3] = 1.0f;
    pass.depthEnabled = false;
    pass.clearDepth = false;
    m_rhi.BeginRenderPass(cmd, pass);
  };
  const auto setBloomViewport = [&]() {
    m_rhi.SetViewport(cmd, {0.0f, 0.0f, static_cast<float>(bloomExtent.width),
                            static_cast<float>(bloomExtent.height), 0.0f, 1.0f});
  };

  // 1) bright-pass：亮部提取到 1/4 分辨率。
  beginPass(m_bloom, true);
  setBloomViewport();
  drawFullscreen(m_brightPipeline, m_sceneColor);
  m_rhi.EndRenderPass(cmd);

  // 2) 高斯模糊：水平 → 垂直（ping-pong），bloom 从硬边亮斑变成柔和泛光。
  beginPass(m_bloomBlur, true);
  setBloomViewport();
  drawFullscreen(m_blurPipeline, m_bloom, 1.0f, 0.0f);
  m_rhi.EndRenderPass(cmd);

  beginPass(m_bloom, true);
  setBloomViewport();
  drawFullscreen(m_blurPipeline, m_bloomBlur, 0.0f, 1.0f);
  m_rhi.EndRenderPass(cmd);

  // 3) tonemap。
  beginPass(m_ldr, true);
  m_rhi.SetViewport(cmd, {0.0f, 0.0f, static_cast<float>(m_extent.width),
                          static_cast<float>(m_extent.height), 0.0f, 1.0f});
  drawFullscreen(m_tonemapPipeline, m_sceneColor);
  m_rhi.EndRenderPass(cmd);

  // 4) bloom 叠加。
  beginPass(m_ldr, false);
  drawFullscreen(m_bloomAddPipeline, m_bloom);
  m_rhi.EndRenderPass(cmd);

  // 5) FXAA 输出到后台缓冲。
  beginPass(m_rhi.GetBackBuffer(), false);
  drawFullscreen(m_fxaaPipeline, m_ldr);
  m_rhi.EndRenderPass(cmd);
}

}  // namespace stratum::render
