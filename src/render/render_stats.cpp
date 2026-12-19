#include "stratum/render/render_stats.h"

#include <cstdio>

namespace stratum::render {

void StatsPrinter::Tick(const rhi::Stats& frameStats, double sortMicros, float dt) {
  m_elapsed += static_cast<double>(dt);
  m_draws += frameStats.draws;
  m_pipes += frameStats.pipelineSwitches;
  m_vertices += frameStats.vertices;
  m_items += frameStats.queueItems;
  m_sortMicros += sortMicros;
  ++m_frames;
  if (m_elapsed < 1.0 || m_frames == 0) return;

  const double frames = static_cast<double>(m_frames);
  std::printf("[stats] draws=%.1f pipes=%.1f verts=%.1f items=%.1f sort_us=%.2f fps=%.1f\n",
              static_cast<double>(m_draws) / frames, static_cast<double>(m_pipes) / frames,
              static_cast<double>(m_vertices) / frames, static_cast<double>(m_items) / frames,
              m_sortMicros / frames, frames / m_elapsed);
  m_elapsed = 0.0;
  m_draws = 0;
  m_pipes = 0;
  m_vertices = 0;
  m_items = 0;
  m_sortMicros = 0.0;
  m_frames = 0;
}

}  // namespace stratum::render
