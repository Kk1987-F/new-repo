#pragma once
// P1 后处理：scene(HDR-ish) → bright-pass → tonemap → bloom add → FXAA → backbuffer。
#include <cstdint>

#include "stratum/rhi/irhi.h"

namespace stratum::render {

// P2 后处理增强：链上可调参数。默认值与 P1 硬编码一致（阈值 0.9 / 强度 0.6 / 曝光 1 / FXAA 开），
// 因此默认运行的参考帧不变。
struct PostProcessParams {
  float bloomThreshold = 0.9f;  // bright-pass 亮度阈值
  float bloomIntensity = 0.6f;  // bloom add 强度（0 = 关闭 bloom）
  float exposure = 1.0f;        // tonemap 前的曝光倍率
  bool fxaa = true;             // false 时最后一 pass 退化为直出
};

class PostProcess {
 public:
  explicit PostProcess(rhi::IRHI& rhi);
  ~PostProcess();
  PostProcess(const PostProcess&) = delete;
  PostProcess& operator=(const PostProcess&) = delete;

  bool Initialize(rhi::Extent2D extent);
  void Shutdown();
  bool Resize(rhi::Extent2D extent);

  rhi::Handle SceneColor() const { return m_sceneColor; }
  rhi::Extent2D Extent() const { return m_extent; }
  void Render(rhi::Handle cmd);

  // 参数即时生效：Render 每帧读取，无需重建 pipeline。
  void SetParams(const PostProcessParams& params) { m_params = params; }
  const PostProcessParams& Params() const { return m_params; }

 private:
  bool CreateResources();
  void DestroyResources();
  rhi::Handle BuildPipeline(const char* fragmentShader, rhi::BlendMode blend, const char* debugName);

  rhi::IRHI& m_rhi;
  rhi::Extent2D m_extent{};
  PostProcessParams m_params{};
  rhi::Handle m_sceneColor = rhi::kInvalidHandle;
  rhi::Handle m_bloom = rhi::kInvalidHandle;
  rhi::Handle m_bloomBlur = rhi::kInvalidHandle;  // 高斯模糊 ping-pong
  rhi::Handle m_ldr = rhi::kInvalidHandle;
  rhi::Handle m_brightPipeline = rhi::kInvalidHandle;
  rhi::Handle m_blurPipeline = rhi::kInvalidHandle;
  rhi::Handle m_tonemapPipeline = rhi::kInvalidHandle;
  rhi::Handle m_bloomAddPipeline = rhi::kInvalidHandle;
  rhi::Handle m_fxaaPipeline = rhi::kInvalidHandle;
  rhi::Handle m_vertexBuffer = rhi::kInvalidHandle;
  rhi::Handle m_indexBuffer = rhi::kInvalidHandle;
  rhi::Handle m_sampler = rhi::kInvalidHandle;
  bool m_initialized = false;
};

}  // namespace stratum::render
