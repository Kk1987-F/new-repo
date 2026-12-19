// §8.4：全部方法 = 计数/打印；无任何 GPU 调用。
#include "null_backend.h"

#include <cstdio>

namespace stratum::rhi {
namespace {

class NullBackend final : public IRHI {
 public:
  explicit NullBackend(const SwapchainDesc&) {
    m_caps.maxTextureSize = 16384;
    m_backBuffer = Make(HandleKind::Texture);
  }

  BackendKind Kind() const override { return BackendKind::Null; }
  const Caps& GetCaps() const override { return m_caps; }
  const Stats& GetStats() const override { return m_stats; }
  Handle GetBackBuffer() const override { return m_backBuffer; }

  Handle CreateBuffer(const BufferDesc&) override { return Make(HandleKind::Buffer); }
  void WriteBuffer(Handle, std::uint64_t, const void*, std::uint64_t) override {}
  Handle CreateTexture(const TextureDesc&) override { return Make(HandleKind::Texture); }
  Handle CreateSampler(const SamplerDesc&) override { return Make(HandleKind::Sampler); }
  Handle CreateShader(const ShaderDesc&) override { return Make(HandleKind::Shader); }
  Handle CreatePipeline(const PipelineDesc&) override { return Make(HandleKind::Pipeline); }
  void Destroy(Handle) override {}

  Handle BeginFrame() override { return Make(HandleKind::CommandBuffer); }
  void BeginRenderPass(Handle, const RenderPassDesc&) override { ++m_stats.passes; }
  void SetViewport(Handle, const Viewport&) override {}
  void SetFrameConstants(Handle, const void*, std::uint32_t) override {}
  void SetPushConstants(Handle, const void*, std::uint32_t) override {}
  void BindPipeline(Handle, Handle) override { ++m_stats.pipelineSwitches; }
  void BindVertexBuffer(Handle, Handle) override {}
  void BindTexture(Handle, Handle, Handle) override {}
  void DrawIndexed(Handle, const DrawIndexedDesc& d) override {
    ++m_stats.draws;
    m_stats.vertices += d.indexCount;
  }
  void EndRenderPass(Handle) override {}
  void EndFrame(Handle) override {  // A3：每帧一行
    ++m_frame;
    std::printf("frame=%u draws=%u passes=%u pipes=%u verts=%llu\n", m_frame, m_stats.draws, m_stats.passes,
                m_stats.pipelineSwitches, static_cast<unsigned long long>(m_stats.vertices));
    m_stats = Stats{};
  }
  void WaitIdle() override {}
  void ResizeSwapchain(Extent2D) override {}
  bool ReadBackBuffer(std::vector<std::uint8_t>&, Extent2D&) override { return false; }

 private:
  Handle Make(HandleKind k) {
    return (std::uint64_t(k) << 56) | (++m_serial & 0x00FFFFFFFFFFFFFFull);
  }

  Caps m_caps{};
  Stats m_stats{};
  Handle m_backBuffer = kInvalidHandle;
  std::uint32_t m_frame = 0;
  std::uint32_t m_serial = 0;
};

}  // namespace

std::unique_ptr<IRHI> CreateNullBackend(const SwapchainDesc& desc) { return std::make_unique<NullBackend>(desc); }

}  // namespace stratum::rhi
