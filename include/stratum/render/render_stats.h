#pragma once
// §7：StatsPrinter，对队列侧 Stats 做 1s 窗口打印（Null/GL/VK 共用，不混用 backend 内部计数）。
#include <cstdint>

#include "stratum/rhi/types.h"

namespace stratum::render {

class StatsPrinter {
 public:
  void Tick(const rhi::Stats& frameStats, double sortMicros, float dt);

 private:
  double m_elapsed = 0.0;
  std::uint64_t m_draws = 0;
  std::uint64_t m_pipes = 0;
  std::uint64_t m_vertices = 0;
  std::uint64_t m_items = 0;
  double m_sortMicros = 0.0;
  std::uint32_t m_frames = 0;
};

}  // namespace stratum::render
