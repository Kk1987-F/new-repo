#pragma once
// §8.3：提交 → stable_sort → 状态剪枝 → DrawIndexed。
// 队列侧统计是 A4 四项相等的唯一口径（backend 无关）。
#include <cstdint>
#include <vector>

#include "stratum/rhi/irhi.h"
#include "stratum/rhi/sort_key.h"

namespace stratum::render {

struct DrawCmd {
  rhi::Handle pipeline = rhi::kInvalidHandle;
  rhi::Handle vertexBuffer = rhi::kInvalidHandle;
  rhi::Handle texture = rhi::kInvalidHandle;
  rhi::Handle sampler = rhi::kInvalidHandle;
  rhi::DrawIndexedDesc draw{};
  // 逐 draw 常量（模型矩阵/基色）。hasPush=false 时 Flush 不调用 SetPushConstants。
  bool hasPush = false;
  rhi::PushConstants push{};
};

class RenderQueue {
 public:
  void BeginFrame(const rhi::RenderPassDesc& pass) {
    m_entries.clear();
    m_pass = pass;
    m_nextIndex = 0;
    m_saturated = 0;
    m_screenDepthViolation = 0;
  }

  // 深度参与：不透明/透明的 3D 与世界空间 2D。depth24 只能来自 sort::QuantizeDepth。
  void Submit(std::uint8_t layer, std::uint16_t material, std::uint32_t depth24, const DrawCmd& cmd) {
    if (layer >= rhi::layer::kScreen2D && depth24 != 0u) ++m_screenDepthViolation;  // §4.5 契约检查
    if (m_nextIndex < 0xFFFFu) {
      ++m_nextIndex;  // 饱和，不回绕
    } else {
      ++m_saturated;
    }
    m_entries.push_back({rhi::sort::SortKey::Build(layer, material, depth24, m_nextIndex), cmd});
  }

  // 屏幕空间：depth 恒 0（契约，不是优化）。
  void SubmitScreen(std::uint8_t layer, std::uint16_t material, const DrawCmd& cmd) {
    Submit(layer, material, 0u, cmd);
  }

  void Flush(rhi::IRHI& rhi, rhi::Handle cmd, rhi::Stats& stats);

  std::uint32_t LastScreenDepthViolations() const { return m_screenDepthViolation; }
  double LastSortMicros() const { return m_lastSortMicros; }

 private:
  struct Entry {
    rhi::sort::SortKey key;
    DrawCmd cmd;
  };

  std::vector<Entry> m_entries;
  rhi::RenderPassDesc m_pass;
  std::uint16_t m_nextIndex = 0;
  std::uint32_t m_saturated = 0;
  std::uint32_t m_screenDepthViolation = 0;
  double m_lastSortMicros = 0.0;
};

}  // namespace stratum::render
