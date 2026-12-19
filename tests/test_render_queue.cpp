// §4.7 配套 + §8.3：状态剪枝计数、index 稳定性、溢出饱和、屏幕层 depth 契约。
#include <cstddef>
#include <cstdint>
#include <iterator>
#include <vector>

#include "stratum/render/render_queue.h"
#include "test_harness.h"

namespace {

using namespace stratum::rhi;  // NOLINT：测试内直接使用 RHI 类型
using stratum::render::DrawCmd;
using stratum::render::RenderQueue;

// 记录调用序列的假后端：不产生任何 GPU 行为，只用于验证队列侧决策。
class RecordingRHI final : public IRHI {
 public:
  BackendKind Kind() const override { return BackendKind::Null; }
  const Caps& GetCaps() const override { return caps_; }
  const Stats& GetStats() const override { return stats_; }
  Handle GetBackBuffer() const override { return backBuffer_; }

  Handle CreateBuffer(const BufferDesc&) override { return Next(HandleKind::Buffer); }
  void WriteBuffer(Handle, std::uint64_t, const void*, std::uint64_t) override {}
  Handle CreateTexture(const TextureDesc&) override { return Next(HandleKind::Texture); }
  Handle CreateSampler(const SamplerDesc&) override { return Next(HandleKind::Sampler); }
  Handle CreateShader(const ShaderDesc&) override { return Next(HandleKind::Shader); }
  Handle CreatePipeline(const PipelineDesc&) override { return Next(HandleKind::Pipeline); }
  void Destroy(Handle) override {}

  Handle BeginFrame() override { return Next(HandleKind::CommandBuffer); }
  void BeginRenderPass(Handle, const RenderPassDesc&) override { ++beginPassCalls; }
  void SetViewport(Handle, const Viewport&) override {}
  void SetFrameConstants(Handle, const void*, std::uint32_t) override { ++frameConstantCalls; }
  void SetPushConstants(Handle, const void*, std::uint32_t) override { ++pushConstantCalls; }
  void BindPipeline(Handle, Handle pipeline) override {
    ++bindPipelineCalls;
    lastPipeline = pipeline;
  }
  void BindVertexBuffer(Handle, Handle buffer) override {
    ++bindVertexBufferCalls;
    lastVertexBuffer = buffer;
  }
  void BindTexture(Handle, Handle texture, Handle sampler) override {
    ++bindTextureCalls;
    lastTexture = texture;
    lastSampler = sampler;
  }
  void DrawIndexed(Handle, const DrawIndexedDesc& desc) override {
    ++drawCalls;
    drawnFirstIndices.push_back(desc.firstIndex);
    drawnIndexCounts.push_back(desc.indexCount);
  }
  void EndRenderPass(Handle) override { ++endPassCalls; }
  void EndFrame(Handle) override {}
  void WaitIdle() override {}
  void ResizeSwapchain(Extent2D) override {}
  bool ReadBackBuffer(std::vector<std::uint8_t>&, Extent2D&) override { return false; }

  int beginPassCalls = 0;
  int endPassCalls = 0;
  int bindPipelineCalls = 0;
  int bindVertexBufferCalls = 0;
  int bindTextureCalls = 0;
  int drawCalls = 0;
  int frameConstantCalls = 0;
  int pushConstantCalls = 0;
  std::vector<std::uint64_t> drawnFirstIndices;
  std::vector<std::uint64_t> drawnIndexCounts;
  Handle lastPipeline = kInvalidHandle;
  Handle lastVertexBuffer = kInvalidHandle;
  Handle lastTexture = kInvalidHandle;
  Handle lastSampler = kInvalidHandle;

 private:
  Handle Next(HandleKind kind) {
    return (std::uint64_t(kind) << 56) | (++serial_ & 0x00FFFFFFFFFFFFFFull);
  }

  Caps caps_{};
  Stats stats_{};
  Handle backBuffer_ = (std::uint64_t(HandleKind::Texture) << 56) | 1ull;
  std::uint64_t serial_ = 0;
};

struct Resources {
  Handle vb = kInvalidHandle;
  Handle ib = kInvalidHandle;
  Handle atlas = kInvalidHandle;
  Handle font = kInvalidHandle;
  Handle sampler = kInvalidHandle;
  Handle pipeOpaque = kInvalidHandle;
  Handle pipeSprite = kInvalidHandle;
  Handle pipeScreen = kInvalidHandle;
};

Resources MakeResources(RecordingRHI& rhi) {
  Resources r;
  r.vb = rhi.CreateBuffer({});
  r.ib = rhi.CreateBuffer({});
  r.atlas = rhi.CreateTexture({});
  r.font = rhi.CreateTexture({});
  r.sampler = rhi.CreateSampler({});
  r.pipeOpaque = rhi.CreatePipeline({});
  r.pipeSprite = rhi.CreatePipeline({});
  r.pipeScreen = rhi.CreatePipeline({});
  return r;
}

DrawCmd MakeCmd(const Resources& r, Handle pipeline, Handle texture, std::uint64_t firstIndex,
                std::uint64_t indexCount) {
  DrawCmd cmd;
  cmd.pipeline = pipeline;
  cmd.vertexBuffer = r.vb;
  cmd.texture = texture;
  cmd.sampler = r.sampler;
  cmd.draw.indexBuffer = r.ib;
  cmd.draw.indexCount = indexCount;
  cmd.draw.firstIndex = firstIndex;
  return cmd;
}

void TestPruningAndOrder() {
  RecordingRHI rhi;
  const Resources r = MakeResources(rhi);
  RenderQueue queue;

  RenderPassDesc pass;
  pass.clearColor = false;
  queue.BeginFrame(pass);

  // 不透明 3D：提交乱序，排序后必须按 depth 近→远。
  queue.Submit(layer::kOpaque3D, 0, sort::QuantizeDepth(0.9f), MakeCmd(r, r.pipeOpaque, r.atlas, 0, 36));
  queue.Submit(layer::kOpaque3D, 0, sort::QuantizeDepth(0.1f), MakeCmd(r, r.pipeOpaque, r.atlas, 1, 36));
  queue.Submit(layer::kOpaque3D, 0, sort::QuantizeDepth(0.5f), MakeCmd(r, r.pipeOpaque, r.atlas, 2, 36));
  queue.Submit(layer::kOpaque3D, 0, sort::QuantizeDepth(0.3f), MakeCmd(r, r.pipeOpaque, r.atlas, 3, 36));

  // 透明 3D：远→近。
  queue.Submit(layer::kTransparent3D, 1, sort::QuantizeDepth(0.8f), MakeCmd(r, r.pipeSprite, r.atlas, 4, 36));
  queue.Submit(layer::kTransparent3D, 1, sort::QuantizeDepth(0.2f), MakeCmd(r, r.pipeSprite, r.atlas, 5, 36));

  // 屏幕层：depth 恒 0。
  queue.SubmitScreen(layer::kHud, 2, MakeCmd(r, r.pipeScreen, r.font, 6, 6));
  queue.SubmitScreen(layer::kUi, 2, MakeCmd(r, r.pipeScreen, r.font, 7, 6));

  Stats stats;
  queue.Flush(rhi, rhi.BeginFrame(), stats);

  EXPECT_EQ(stats.draws, 8u);
  EXPECT_EQ(stats.passes, 1u);
  EXPECT_EQ(stats.queueItems, 8u);
  EXPECT_EQ(stats.pipelineSwitches, 3u);  // opaque → sprite → screen
  EXPECT_EQ(stats.vertices, 228u);        // 4*36 + 2*36 + 2*6
  EXPECT_EQ(stats.indexSaturated, 0u);
  EXPECT_EQ(stats.screenDepthViolation, 0u);

  // 状态剪枝：8 个 draw 只应产生 3 次 pipeline / 1 次 VB / 2 次纹理绑定。
  EXPECT_EQ(rhi.beginPassCalls, 1);
  EXPECT_EQ(rhi.endPassCalls, 1);
  EXPECT_EQ(rhi.drawCalls, 8);
  EXPECT_EQ(rhi.bindPipelineCalls, 3);
  EXPECT_EQ(rhi.bindVertexBufferCalls, 1);
  EXPECT_EQ(rhi.bindTextureCalls, 2);

  const std::uint64_t expectedOrder[] = {1, 3, 2, 0, 4, 5, 6, 7};
  EXPECT_EQ(rhi.drawnFirstIndices.size(), std::size(expectedOrder));
  for (std::size_t i = 0; i < std::size(expectedOrder); ++i) {
    EXPECT_EQ_U64(rhi.drawnFirstIndices[i], expectedOrder[i]);
  }
}

void TestSubmissionOrderStability() {
  RecordingRHI rhi;
  const Resources r = MakeResources(rhi);
  RenderQueue queue;

  RenderPassDesc pass;
  queue.BeginFrame(pass);
  for (std::uint32_t i = 0; i < 100; ++i) {
    queue.Submit(layer::kOpaque3D, 0, sort::QuantizeDepth(0.5f), MakeCmd(r, r.pipeOpaque, r.atlas, i, 3));
  }

  Stats stats;
  queue.Flush(rhi, rhi.BeginFrame(), stats);
  EXPECT_EQ(stats.draws, 100u);
  EXPECT_EQ(rhi.drawnFirstIndices.size(), 100u);
  for (std::size_t i = 0; i < rhi.drawnFirstIndices.size(); ++i) {
    EXPECT_EQ_U64(rhi.drawnFirstIndices[i], i);
  }
}

void TestOverflowSaturation() {
  RecordingRHI rhi;
  const Resources r = MakeResources(rhi);
  RenderQueue queue;

  RenderPassDesc pass;
  queue.BeginFrame(pass);
  constexpr std::uint32_t kSubmitCount = 70000;
  for (std::uint32_t i = 0; i < kSubmitCount; ++i) {
    queue.Submit(layer::kOpaque3D, 0, 0u, MakeCmd(r, r.pipeOpaque, r.atlas, i, 1));
  }

  Stats stats;
  queue.Flush(rhi, rhi.BeginFrame(), stats);

  EXPECT_EQ(stats.draws, kSubmitCount);
  EXPECT_EQ(stats.queueItems, kSubmitCount);
  EXPECT_EQ(stats.indexSaturated, kSubmitCount - 65535u);  // 饱和在 0xFFFF，不回绕
  EXPECT_EQ(rhi.drawCalls, static_cast<int>(kSubmitCount));

  // 前 65535 条严格按 index 升序 ⇒ 回放顺序必须等于提交顺序。
  int orderViolations = 0;
  for (std::size_t i = 0; i < rhi.drawnFirstIndices.size(); ++i) {
    if (rhi.drawnFirstIndices[i] != i) ++orderViolations;
  }
  EXPECT_EQ(orderViolations, 0);
}

void TestScreenDepthContract() {
  RecordingRHI rhi;
  const Resources r = MakeResources(rhi);
  RenderQueue queue;

  RenderPassDesc pass;
  queue.BeginFrame(pass);
  // 违规提交：屏幕层带非 0 depth。必须计数，且仍按 index（提交序）排。
  queue.Submit(layer::kUi, 0, 12345u, MakeCmd(r, r.pipeScreen, r.font, 0, 6));
  queue.SubmitScreen(layer::kUi, 1, MakeCmd(r, r.pipeScreen, r.font, 1, 6));

  Stats stats;
  queue.Flush(rhi, rhi.BeginFrame(), stats);

  EXPECT_EQ(stats.screenDepthViolation, 1u);
  EXPECT_EQ(stats.draws, 2u);
  EXPECT_EQ_U64(rhi.drawnFirstIndices[0], 0u);
  EXPECT_EQ_U64(rhi.drawnFirstIndices[1], 1u);
}

}  // namespace

void RunRenderQueueTests() {
  TestPruningAndOrder();
  TestSubmissionOrderStability();
  TestOverflowSaturation();
  TestScreenDepthContract();
}
