// §8.3：排序 + 按状态变化剪枝 + 队列侧计数。
#include "stratum/render/render_queue.h"

#include <algorithm>
#include <chrono>
#include <cstring>

namespace stratum::render {

void RenderQueue::Flush(rhi::IRHI& rhi, rhi::Handle cmd, rhi::Stats& stats) {
  const auto sortBegin = std::chrono::steady_clock::now();
  std::stable_sort(m_entries.begin(), m_entries.end(),
                   [](const Entry& a, const Entry& b) { return rhi::sort::KeyLess(a.key, b.key); });
  const auto sortEnd = std::chrono::steady_clock::now();
  m_lastSortMicros = std::chrono::duration<double, std::micro>(sortEnd - sortBegin).count();

  stats.passes += 1;
  stats.queueItems += static_cast<std::uint32_t>(m_entries.size());
  stats.indexSaturated += m_saturated;
  stats.screenDepthViolation += m_screenDepthViolation;

  rhi.BeginRenderPass(cmd, m_pass);

  rhi::Handle lastPipe = rhi::kInvalidHandle;
  rhi::Handle lastVb = rhi::kInvalidHandle;
  rhi::Handle lastTex = rhi::kInvalidHandle;
  rhi::Handle lastSmp = rhi::kInvalidHandle;
  rhi::PushConstants lastPush{};
  bool hasLastPush = false;
  bool first = true;

  for (const Entry& e : m_entries) {
    const DrawCmd& d = e.cmd;
    if (first || d.pipeline != lastPipe) {
      rhi.BindPipeline(cmd, d.pipeline);
      lastPipe = d.pipeline;
      ++stats.pipelineSwitches;
    }
    if (first || d.vertexBuffer != lastVb) {
      rhi.BindVertexBuffer(cmd, d.vertexBuffer);
      lastVb = d.vertexBuffer;
    }
    if (first || d.texture != lastTex || d.sampler != lastSmp) {
      rhi.BindTexture(cmd, d.texture, d.sampler);
      lastTex = d.texture;
      lastSmp = d.sampler;
    }
    if (d.hasPush && (!hasLastPush || std::memcmp(&lastPush, &d.push, sizeof(rhi::PushConstants)) != 0)) {
      rhi.SetPushConstants(cmd, &d.push, static_cast<std::uint32_t>(sizeof(rhi::PushConstants)));
      lastPush = d.push;
      hasLastPush = true;
    }
    rhi.DrawIndexed(cmd, d.draw);
    ++stats.draws;
    stats.vertices += d.draw.indexCount;
    first = false;
  }

  rhi.EndRenderPass(cmd);

  m_entries.clear();
  m_nextIndex = 0;
  m_saturated = 0;
  m_screenDepthViolation = 0;
}

}  // namespace stratum::render
