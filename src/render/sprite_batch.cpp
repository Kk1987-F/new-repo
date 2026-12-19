// §4.8：保序 + 按图集 run 合批。单图集下 256 个世界精灵 = 1 次 draw。
#include "stratum/render/sprite_batch.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <numeric>

namespace stratum::render {
namespace {

constexpr std::uint32_t kIndexPattern[6] = {0, 1, 2, 0, 2, 3};

std::uint32_t DepthToKey(const Camera3D& camera, float viewDepth) {
  const float d01 = (viewDepth - camera.Near()) / (camera.Far() - camera.Near());
  return rhi::sort::QuantizeDepth(d01);
}

}  // namespace

SpriteBatch::SpriteBatch(rhi::IRHI& rhi) : m_rhi(rhi) {}

SpriteBatch::~SpriteBatch() { Shutdown(); }

bool SpriteBatch::CreateBatchBuffer(BatchBuffer* buffer) {
  rhi::BufferDesc vbDesc;
  vbDesc.size = static_cast<std::uint64_t>(kMaxQuads) * 4ull * sizeof(SpriteVertex);
  vbDesc.usage = rhi::BufferUsage::Vertex;
  vbDesc.memory = rhi::MemoryUsage::CpuVisible;
  vbDesc.debugName = "sprite.vb";
  buffer->vertexBuffer = m_rhi.CreateBuffer(vbDesc);

  rhi::BufferDesc ibDesc;
  ibDesc.size = static_cast<std::uint64_t>(kMaxQuads) * 6ull * sizeof(std::uint32_t);
  ibDesc.usage = rhi::BufferUsage::Index;
  ibDesc.memory = rhi::MemoryUsage::GpuOnly;
  ibDesc.debugName = "sprite.ib";
  buffer->indexBuffer = m_rhi.CreateBuffer(ibDesc);

  std::vector<std::uint32_t> indices(static_cast<std::size_t>(kMaxQuads) * 6u);
  for (std::uint32_t quad = 0; quad < kMaxQuads; ++quad) {
    for (std::uint32_t i = 0; i < 6; ++i) {
      indices[static_cast<std::size_t>(quad) * 6u + i] = quad * 4u + kIndexPattern[i];
    }
  }
  m_rhi.WriteBuffer(buffer->indexBuffer, 0, indices.data(),
                    static_cast<std::uint64_t>(indices.size() * sizeof(std::uint32_t)));
  return buffer->vertexBuffer != rhi::kInvalidHandle && buffer->indexBuffer != rhi::kInvalidHandle;
}

bool SpriteBatch::Initialize() {
  if (m_initialized) return true;
  m_world.reserve(1024);
  m_screen.reserve(256);
  m_worldVertices.reserve(static_cast<std::size_t>(kMaxQuads) * 4u);
  m_screenVertices.reserve(static_cast<std::size_t>(kMaxQuads) * 4u);
  if (!CreateBatchBuffer(&m_worldBuffer) || !CreateBatchBuffer(&m_screenBuffer)) {
    std::fprintf(stderr, "stratum: SpriteBatch 缓冲区创建失败\n");
    return false;
  }
  m_initialized = true;
  return true;
}

void SpriteBatch::Shutdown() {
  if (!m_initialized) return;
  if (m_worldBuffer.vertexBuffer != rhi::kInvalidHandle) m_rhi.Destroy(m_worldBuffer.vertexBuffer);
  if (m_worldBuffer.indexBuffer != rhi::kInvalidHandle) m_rhi.Destroy(m_worldBuffer.indexBuffer);
  if (m_screenBuffer.vertexBuffer != rhi::kInvalidHandle) m_rhi.Destroy(m_screenBuffer.vertexBuffer);
  if (m_screenBuffer.indexBuffer != rhi::kInvalidHandle) m_rhi.Destroy(m_screenBuffer.indexBuffer);
  m_worldBuffer = BatchBuffer{};
  m_screenBuffer = BatchBuffer{};
  m_initialized = false;
}

std::uint16_t SpriteBatch::RegisterAtlas(rhi::Handle texture, rhi::Handle sampler) {
  if (m_atlases.size() >= 0xFFFFu) return 0;
  m_atlases.push_back(AtlasRef{texture, sampler});
  return static_cast<std::uint16_t>(m_atlases.size() - 1);
}

void SpriteBatch::BeginFrame() {
  m_world.clear();
  m_screen.clear();
}

void SpriteBatch::AddWorldSprite(std::uint8_t layer, std::uint16_t atlas, const glm::vec3& position,
                                 const glm::vec2& size, float rotationDeg, const glm::vec4& tint,
                                 const glm::vec2& uvMin, const glm::vec2& uvMax) {
  Sprite sprite;
  sprite.worldPosition = position;
  sprite.size = size;
  sprite.rotationDeg = rotationDeg;
  sprite.tint = tint;
  sprite.uvMin = uvMin;
  sprite.uvMax = uvMax;
  sprite.atlas = atlas;
  sprite.layer = layer;
  m_world.push_back(sprite);
}

void SpriteBatch::AddScreenSprite(std::uint8_t layer, std::uint16_t atlas, const glm::vec2& topLeft,
                                  const glm::vec2& size, float rotationDeg, const glm::vec4& tint,
                                  const glm::vec2& uvMin, const glm::vec2& uvMax) {
  Sprite sprite;
  sprite.screenPosition = topLeft;
  sprite.size = size;
  sprite.rotationDeg = rotationDeg;
  sprite.tint = tint;
  sprite.uvMin = uvMin;
  sprite.uvMax = uvMax;
  sprite.atlas = atlas;
  sprite.layer = layer;
  m_screen.push_back(sprite);
}

void SpriteBatch::BuildWorldQuad(std::vector<SpriteVertex>* vertices, const Sprite& sprite,
                                 const Camera3D& camera) {
  const glm::mat4 view = camera.View();
  const glm::mat4 viewProjection = camera.ViewProjection();
  const glm::vec3 right(view[0][0], view[1][0], view[2][0]);
  const glm::vec3 up(view[0][1], view[1][1], view[2][1]);
  const float radians = glm::radians(sprite.rotationDeg);
  const float cosine = std::cos(radians);
  const float sine = std::sin(radians);
  const float halfW = sprite.size.x * 0.5f;
  const float halfH = sprite.size.y * 0.5f;
  const glm::vec2 corners[4] = {{-halfW, -halfH}, {halfW, -halfH}, {halfW, halfH}, {-halfW, halfH}};
  const glm::vec2 uvs[4] = {{sprite.uvMin.x, sprite.uvMin.y},
                            {sprite.uvMax.x, sprite.uvMin.y},
                            {sprite.uvMax.x, sprite.uvMax.y},
                            {sprite.uvMin.x, sprite.uvMax.y}};
  for (int i = 0; i < 4; ++i) {
    const float rx = corners[i].x * cosine - corners[i].y * sine;
    const float ry = corners[i].x * sine + corners[i].y * cosine;
    const glm::vec3 world = sprite.worldPosition + right * rx + up * ry;
    const glm::vec4 clip = viewProjection * glm::vec4(world, 1.0f);
    SpriteVertex vertex{};
    vertex.clip[0] = clip.x;
    vertex.clip[1] = clip.y;
    vertex.clip[2] = clip.z;
    vertex.clip[3] = clip.w;
    vertex.uv[0] = uvs[i].x;
    vertex.uv[1] = uvs[i].y;
    vertex.tint[0] = sprite.tint.r;
    vertex.tint[1] = sprite.tint.g;
    vertex.tint[2] = sprite.tint.b;
    vertex.tint[3] = sprite.tint.a;
    vertices->push_back(vertex);
  }
}

void SpriteBatch::BuildScreenQuad(std::vector<SpriteVertex>* vertices, const Sprite& sprite,
                                  const rhi::Extent2D& extent) const {
  if (extent.width == 0 || extent.height == 0) return;
  const float width = static_cast<float>(extent.width);
  const float height = static_cast<float>(extent.height);
  const float radians = glm::radians(sprite.rotationDeg);
  const float cosine = std::cos(radians);
  const float sine = std::sin(radians);
  const float halfW = sprite.size.x * 0.5f;
  const float halfH = sprite.size.y * 0.5f;
  const glm::vec2 center = sprite.screenPosition + sprite.size * 0.5f;
  const glm::vec2 corners[4] = {{-halfW, -halfH}, {halfW, -halfH}, {halfW, halfH}, {-halfW, halfH}};
  const glm::vec2 uvs[4] = {{sprite.uvMin.x, sprite.uvMax.y},
                            {sprite.uvMax.x, sprite.uvMax.y},
                            {sprite.uvMax.x, sprite.uvMin.y},
                            {sprite.uvMin.x, sprite.uvMin.y}};
  for (int i = 0; i < 4; ++i) {
    const float rx = corners[i].x * cosine - corners[i].y * sine;
    const float ry = corners[i].x * sine + corners[i].y * cosine;
    const float px = center.x + rx;
    const float py = center.y + ry;
    SpriteVertex vertex{};
    vertex.clip[0] = 2.0f * px / width - 1.0f;
    vertex.clip[1] = 1.0f - 2.0f * py / height;
    vertex.clip[2] = 0.0f;
    vertex.clip[3] = 1.0f;
    vertex.uv[0] = uvs[i].x;
    vertex.uv[1] = uvs[i].y;
    vertex.tint[0] = sprite.tint.r;
    vertex.tint[1] = sprite.tint.g;
    vertex.tint[2] = sprite.tint.b;
    vertex.tint[3] = sprite.tint.a;
    vertices->push_back(vertex);
  }
}

void SpriteBatch::FlushWorld(RenderQueue& queue, Renderer& renderer, const Camera3D& camera) {
  if (m_world.empty() || !m_initialized) return;
  const std::size_t count = std::min<std::size_t>(m_world.size(), kMaxQuads);
  if (m_world.size() > kMaxQuads) {
    std::fprintf(stderr, "stratum: 世界精灵超过单帧上限 %u，已截断\n", kMaxQuads);
  }

  const glm::mat4 view = camera.View();
  std::vector<std::uint32_t> order(count);
  std::iota(order.begin(), order.end(), 0u);
  std::stable_sort(order.begin(), order.end(), [&](std::uint32_t a, std::uint32_t b) {
    const float depthA = -(view * glm::vec4(m_world[a].worldPosition, 1.0f)).z;
    const float depthB = -(view * glm::vec4(m_world[b].worldPosition, 1.0f)).z;
    return depthA > depthB;  // 透明：远 → 近
  });

  m_worldVertices.clear();
  std::vector<Run> runs;
  runs.reserve(8);
  for (const std::uint32_t index : order) {
    const Sprite& sprite = m_world[index];
    if (runs.empty() || runs.back().atlas != sprite.atlas || runs.back().layer != sprite.layer) {
      Run run;
      run.firstIndex = static_cast<std::uint32_t>(m_worldVertices.size() / 4u) * 6u;
      run.atlas = sprite.atlas;
      run.layer = sprite.layer;
      const float viewDepth = -(view * glm::vec4(sprite.worldPosition, 1.0f)).z;
      run.depth24 = DepthToKey(camera, viewDepth);
      runs.push_back(run);
    }
    BuildWorldQuad(&m_worldVertices, sprite, camera);
    ++runs.back().quadCount;
  }

  if (!m_worldVertices.empty()) {
    m_rhi.WriteBuffer(m_worldBuffer.vertexBuffer, 0, m_worldVertices.data(),
                      static_cast<std::uint64_t>(m_worldVertices.size() * sizeof(SpriteVertex)));
  }
  for (const Run& run : runs) {
    if (run.atlas >= m_atlases.size()) continue;
    DrawCmd cmd;
    cmd.pipeline = renderer.SpriteWorldPipeline();
    cmd.vertexBuffer = m_worldBuffer.vertexBuffer;
    cmd.texture = m_atlases[run.atlas].texture;
    cmd.sampler = m_atlases[run.atlas].sampler;
    cmd.draw.indexBuffer = m_worldBuffer.indexBuffer;
    cmd.draw.indexCount = static_cast<std::uint64_t>(run.quadCount) * 6ull;
    cmd.draw.firstIndex = run.firstIndex;
    cmd.draw.vertexOffset = 0;
    queue.Submit(run.layer, run.atlas, run.depth24, cmd);
  }
}

void SpriteBatch::FlushScreen(RenderQueue& queue, Renderer& renderer, const rhi::Extent2D& extent) {
  if (m_screen.empty() || !m_initialized) return;
  const std::size_t count = std::min<std::size_t>(m_screen.size(), kMaxQuads);
  if (m_screen.size() > kMaxQuads) {
    std::fprintf(stderr, "stratum: 屏幕精灵超过单帧上限 %u，已截断\n", kMaxQuads);
  }

  std::vector<std::uint32_t> order(count);
  std::iota(order.begin(), order.end(), 0u);
  std::stable_sort(order.begin(), order.end(), [&](std::uint32_t a, std::uint32_t b) {
    return m_screen[a].layer < m_screen[b].layer;
  });

  m_screenVertices.clear();
  std::vector<Run> runs;
  runs.reserve(8);
  for (const std::uint32_t index : order) {
    const Sprite& sprite = m_screen[index];
    if (runs.empty() || runs.back().atlas != sprite.atlas || runs.back().layer != sprite.layer) {
      Run run;
      run.firstIndex = static_cast<std::uint32_t>(m_screenVertices.size() / 4u) * 6u;
      run.atlas = sprite.atlas;
      run.layer = sprite.layer;
      runs.push_back(run);
    }
    BuildScreenQuad(&m_screenVertices, sprite, extent);
    ++runs.back().quadCount;
  }

  if (!m_screenVertices.empty()) {
    m_rhi.WriteBuffer(m_screenBuffer.vertexBuffer, 0, m_screenVertices.data(),
                      static_cast<std::uint64_t>(m_screenVertices.size() * sizeof(SpriteVertex)));
  }
  for (const Run& run : runs) {
    if (run.atlas >= m_atlases.size()) continue;
    DrawCmd cmd;
    cmd.pipeline = renderer.SpriteScreenPipeline();
    cmd.vertexBuffer = m_screenBuffer.vertexBuffer;
    cmd.texture = m_atlases[run.atlas].texture;
    cmd.sampler = m_atlases[run.atlas].sampler;
    cmd.draw.indexBuffer = m_screenBuffer.indexBuffer;
    cmd.draw.indexCount = static_cast<std::uint64_t>(run.quadCount) * 6ull;
    cmd.draw.firstIndex = run.firstIndex;
    cmd.draw.vertexOffset = 0;
    queue.SubmitScreen(run.layer, run.atlas, cmd);
  }
}

}  // namespace stratum::render
