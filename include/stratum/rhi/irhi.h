#pragma once
// §8.2：唯一抽象基类 + uint64 句柄（ADR-001）。零图形 API 类型（I1）。
#include <memory>
#include <vector>

#include "stratum/rhi/types.h"

namespace stratum::rhi {

class IRHI {
 public:
  virtual ~IRHI() = default;

  virtual BackendKind Kind() const = 0;
  virtual const Caps& GetCaps() const = 0;
  virtual const Stats& GetStats() const = 0;  // 后端内部诊断，不是 A4 口径

  virtual Handle GetBackBuffer() const = 0;  // 当前帧颜色目标

  virtual Handle CreateBuffer(const BufferDesc&) = 0;
  virtual void WriteBuffer(Handle buffer, std::uint64_t offset, const void* src, std::uint64_t bytes) = 0;
  virtual Handle CreateTexture(const TextureDesc&) = 0;
  virtual Handle CreateSampler(const SamplerDesc&) = 0;
  virtual Handle CreateShader(const ShaderDesc&) = 0;
  virtual Handle CreatePipeline(const PipelineDesc&) = 0;
  virtual void Destroy(Handle) = 0;

  virtual Handle BeginFrame() = 0;
  virtual void BeginRenderPass(Handle cmd, const RenderPassDesc&) = 0;
  virtual void SetViewport(Handle cmd, const Viewport&) = 0;
  virtual void SetFrameConstants(Handle cmd, const void* data, std::uint32_t bytes) = 0;
  virtual void SetPushConstants(Handle cmd, const void* data, std::uint32_t bytes) = 0;
  virtual void BindPipeline(Handle cmd, Handle pipeline) = 0;
  virtual void BindVertexBuffer(Handle cmd, Handle buffer) = 0;
  virtual void BindTexture(Handle cmd, Handle texture, Handle sampler) = 0;
  virtual void DrawIndexed(Handle cmd, const DrawIndexedDesc&) = 0;
  virtual void EndRenderPass(Handle cmd) = 0;
  virtual void EndFrame(Handle cmd) = 0;  // 提交 + Present
  virtual void WaitIdle() = 0;

  virtual void ResizeSwapchain(Extent2D) = 0;

  // 诊断/参考帧用：返回当前后缓冲 RGBA8（行优先，自下而上）。Null 返回 false。
  virtual bool ReadBackBuffer(std::vector<std::uint8_t>& rgba, Extent2D& size) = 0;
};

// 唯一后端入口（不变式 I4）。上层只见 IRHI。
std::unique_ptr<IRHI> CreateRHIBackend(BackendKind kind, const SwapchainDesc& desc);

}  // namespace stratum::rhi
