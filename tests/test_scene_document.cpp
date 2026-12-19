// P1 gate：B2 序列化 round-trip、B3 编辑器改 Transform 生效且 draws 不变、B7 删除实体 draws 递减。
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <memory>
#include <string>

#include <glm/glm.hpp>

#include "stratum/render/render_queue.h"
#include "stratum/render/renderer.h"
#include "stratum/render/sprite_batch.h"
#include "stratum/rhi/irhi.h"
#include "stratum/scene/scene_document.h"
#include "stratum/scene/world.h"
#include "test_harness.h"

namespace {

std::string ReadAll(const std::filesystem::path& path) {
  std::ifstream file(path, std::ios::binary);
  if (!file) return {};
  return std::string(std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>());
}

class WorldHarness {
 public:
  bool Initialize(const std::string& scenePath) {
    m_rhi = stratum::rhi::CreateRHIBackend(stratum::rhi::BackendKind::Null, {});
    if (m_rhi == nullptr) return false;
    m_renderer = std::make_unique<stratum::render::Renderer>(*m_rhi);
    if (!m_renderer->Initialize()) return false;
    m_sprites = std::make_unique<stratum::render::SpriteBatch>(*m_rhi);
    if (!m_sprites->Initialize()) return false;
    m_world = std::make_unique<stratum::scene::World>();
    return m_world->Load(scenePath, *m_rhi, *m_renderer);
  }

  stratum::scene::World& World() { return *m_world; }

  std::uint32_t DrawCount() {
    stratum::rhi::RenderPassDesc pass;
    pass.clearColor = false;
    pass.depthEnabled = true;
    m_queue.BeginFrame(pass);
    m_sprites->BeginFrame();
    m_world->Extract(m_queue, *m_renderer, *m_sprites);
    m_sprites->FlushWorld(m_queue, *m_renderer, m_world->Camera());
    const stratum::rhi::Handle cmd = m_rhi->BeginFrame();
    stratum::rhi::Stats stats;
    m_queue.Flush(*m_rhi, cmd, stats);
    return stats.draws;
  }

 private:
  std::unique_ptr<stratum::rhi::IRHI> m_rhi;
  std::unique_ptr<stratum::render::Renderer> m_renderer;
  std::unique_ptr<stratum::render::SpriteBatch> m_sprites;
  std::unique_ptr<stratum::scene::World> m_world;
  stratum::render::RenderQueue m_queue;
};

entt::entity FirstMesh(const stratum::scene::World& world) {
  for (const entt::entity entity : world.Entities()) {
    if (world.EntityType(entity) == "Mesh") return entity;
  }
  return entt::null;
}

}  // namespace

void RunSceneDocumentTests() {
  using namespace stratum;

  // B2：Save(A) → Load → Save(B)，两份文本逐字节相等。
  const std::filesystem::path source = "assets/scene01.json";
  const std::filesystem::path pathA = std::filesystem::temp_directory_path() / "stratum_scene_a.json";
  const std::filesystem::path pathB = std::filesystem::temp_directory_path() / "stratum_scene_b.json";
  scene::SceneDocument document;
  std::string error;
  EXPECT_TRUE(scene::LoadSceneDocument(source.string(), &document, &error));
  EXPECT_TRUE(!document.meshes.empty());
  EXPECT_TRUE(!document.lights.empty());
  EXPECT_TRUE(scene::SaveSceneDocument(pathA.string(), document, &error));
  scene::SceneDocument loaded;
  EXPECT_TRUE(scene::LoadSceneDocument(pathA.string(), &loaded, &error));
  EXPECT_TRUE(scene::SaveSceneDocument(pathB.string(), loaded, &error));
  const std::string textA = ReadAll(pathA);
  const std::string textB = ReadAll(pathB);
  EXPECT_TRUE(!textA.empty());
  EXPECT_EQ(textA.size(), textB.size());
  EXPECT_TRUE(textA == textB);
  std::filesystem::remove(pathA);
  std::filesystem::remove(pathB);

  // B2（World 级）：World::Save → Load → Save 也必须逐字节一致。
  const std::filesystem::path worldA = "assets/.test_scene_roundtrip_a.json";
  const std::filesystem::path worldB = "assets/.test_scene_roundtrip_b.json";
  {
    WorldHarness saveHarness;
    EXPECT_TRUE(saveHarness.Initialize(source.string()));
    EXPECT_TRUE(saveHarness.World().Save(worldA.string(), &error));
  }
  {
    WorldHarness loadHarness;
    const bool worldLoaded = loadHarness.Initialize(worldA.string());
    EXPECT_TRUE(worldLoaded);
    if (worldLoaded) EXPECT_TRUE(loadHarness.World().Save(worldB.string(), &error));
  }
  const std::string worldTextA = ReadAll(worldA);
  const std::string worldTextB = ReadAll(worldB);
  EXPECT_TRUE(!worldTextA.empty());
  EXPECT_TRUE(worldTextA == worldTextB);
  std::filesystem::remove(worldA);
  std::filesystem::remove(worldB);

  // B3/B7：编辑器修改 Transform 与删除实体。
  WorldHarness harness;
  const bool initialized = harness.Initialize(source.string());
  EXPECT_TRUE(initialized);
  if (!initialized) return;
  scene::World& world = harness.World();
  const entt::entity mesh = FirstMesh(world);
  EXPECT_TRUE(mesh != entt::null);
  if (mesh == entt::null) return;

  scene::Transform transform;
  EXPECT_TRUE(world.GetTransform(mesh, &transform));
  const glm::mat4 before = transform.Matrix();
  const std::uint32_t drawsBefore = harness.DrawCount();
  transform.position.x += 1.0f;
  EXPECT_TRUE(world.SetTransform(mesh, transform));
  scene::Transform updated;
  EXPECT_TRUE(world.GetTransform(mesh, &updated));
  const glm::mat4 after = updated.Matrix();
  EXPECT_TRUE(std::fabs(after[3][0] - before[3][0] - 1.0f) < 1e-4f);
  EXPECT_TRUE(std::fabs(after[3][0] - before[3][0]) >= 1e-3f);
  EXPECT_EQ(harness.DrawCount(), drawsBefore);

  const std::uint32_t beforeDelete = harness.DrawCount();
  EXPECT_TRUE(world.DestroyEntity(mesh));
  const std::uint32_t afterDelete = harness.DrawCount();
  EXPECT_EQ(afterDelete + 2u, beforeDelete);
}
