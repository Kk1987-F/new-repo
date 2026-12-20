// §5.1：场景装载/提取 + P1 文档、编辑器操作与固定步长插值。
#include "stratum/scene/world.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <map>
#include <string>
#include <utility>

#include <glm/gtc/type_ptr.hpp>

#include "stratum/asset/gltf_loader.h"

#include "../asset/io_util.h"

namespace stratum::scene {
namespace {

// §5.1：3D 视锥剔除（2D 不剔除）。Gribb/Hartmann 平面提取 + AABB p-vertex 测试。
struct Frustum {
  glm::vec4 planes[6];
};

Frustum BuildFrustum(const glm::mat4& viewProjection) {
  const auto row = [&](int index) {
    return glm::vec4(viewProjection[0][index], viewProjection[1][index], viewProjection[2][index],
                     viewProjection[3][index]);
  };
  Frustum frustum;
  const glm::vec4 r0 = row(0);
  const glm::vec4 r1 = row(1);
  const glm::vec4 r2 = row(2);
  const glm::vec4 r3 = row(3);
  frustum.planes[0] = r3 + r0;
  frustum.planes[1] = r3 - r0;
  frustum.planes[2] = r3 + r1;
  frustum.planes[3] = r3 - r1;
  frustum.planes[4] = r3 + r2;
  frustum.planes[5] = r3 - r2;
  for (glm::vec4& plane : frustum.planes) {
    const glm::vec3 normal(plane);
    const float length = glm::length(normal);
    if (length > 0.0f) plane /= length;
  }
  return frustum;
}

bool AabbVisible(const Frustum& frustum, const glm::vec3& min, const glm::vec3& max) {
  for (const glm::vec4& plane : frustum.planes) {
    const glm::vec3 positive(plane.x >= 0.0f ? max.x : min.x, plane.y >= 0.0f ? max.y : min.y,
                             plane.z >= 0.0f ? max.z : min.z);
    if (glm::dot(glm::vec3(plane), positive) + plane.w < 0.0f) return false;
  }
  return true;
}

void TransformBounds(const asset::Aabb& local, const glm::mat4& model, glm::vec3* min, glm::vec3* max) {
  const glm::vec3 corners[8] = {
      {local.min.x, local.min.y, local.min.z}, {local.max.x, local.min.y, local.min.z},
      {local.min.x, local.max.y, local.min.z}, {local.max.x, local.max.y, local.min.z},
      {local.min.x, local.min.y, local.max.z}, {local.max.x, local.min.y, local.max.z},
      {local.min.x, local.max.y, local.max.z}, {local.max.x, local.max.y, local.max.z},
  };
  *min = glm::vec3(1e30f);
  *max = glm::vec3(-1e30f);
  for (const glm::vec3& corner : corners) {
    const glm::vec3 world = glm::vec3(model * glm::vec4(corner, 1.0f));
    *min = glm::min(*min, world);
    *max = glm::max(*max, world);
  }
}

float InterpolatedSpin(const Spin* spin, float alpha) {
  if (spin == nullptr) return 0.0f;
  return glm::mix(spin->previousDeg, spin->currentDeg, alpha);
}

}  // namespace

std::uint32_t World::DepthFor(const render::Camera3D& camera, const glm::mat4& view,
                              const glm::vec3& worldPosition) const {
  const glm::vec3 viewPosition = glm::vec3(view * glm::vec4(worldPosition, 1.0f));
  const float viewDepth = -viewPosition.z;
  const float d01 = (viewDepth - camera.Near()) / (camera.Far() - camera.Near());
  return rhi::sort::QuantizeDepth(d01);
}

void World::Clear() { m_registry.clear(); }

entt::entity World::CreateMeshEntity(const MeshInstanceDesc& desc, const stratum::asset::Mesh& mesh,
                                     const std::string& name, render::Renderer& renderer) {
  Transform transform;
  transform.position = desc.position;
  transform.rotationYDeg = desc.rotationY;
  transform.scale = desc.scale;
  render::GpuMesh gpu = renderer.UploadMesh(mesh);
  const entt::entity entity = m_registry.create();
  m_registry.emplace<Name>(entity, Name{name});
  m_registry.emplace<Transform>(entity, transform);
  m_registry.emplace<MeshRenderer>(entity, MeshRenderer{mesh, std::move(gpu), desc.gltf});
  return entity;
}

void World::CreateSpriteEntities() {
  const SpriteFieldDesc& field = m_document.sprites;
  const std::uint32_t columns = field.columns == 0 ? 1 : field.columns;
  const std::uint32_t atlasColumns = field.atlasColumns == 0 ? 1 : field.atlasColumns;
  const std::uint32_t atlasRows = field.atlasRows == 0 ? 1 : field.atlasRows;
  const std::uint32_t cellCount = atlasColumns * atlasRows;
  for (std::uint32_t i = 0; i < field.count; ++i) {
    const std::uint32_t row = i / columns;
    const std::uint32_t col = i % columns;
    Transform transform;
    transform.position = field.origin + glm::vec3(field.spacing.x * static_cast<float>(col),
                                                  field.spacing.y * static_cast<float>(row), 0.0f);
    const std::uint32_t cell = i % cellCount;
    const std::uint32_t atlasCol = cell % atlasColumns;
    const std::uint32_t atlasRow = cell / atlasColumns;
    SpriteRenderer sprite;
    sprite.size = field.size;
    sprite.uvMin = {static_cast<float>(atlasCol) / static_cast<float>(atlasColumns),
                    1.0f - static_cast<float>(atlasRow + 1) / static_cast<float>(atlasRows)};
    sprite.uvMax = {static_cast<float>(atlasCol + 1) / static_cast<float>(atlasColumns),
                    1.0f - static_cast<float>(atlasRow) / static_cast<float>(atlasRows)};
    sprite.tint = {1.0f, 1.0f, 1.0f, field.alpha};
    sprite.atlas = 0;
    sprite.layer = rhi::layer::kTransparentWorld2D;
    sprite.worldSpace = true;
    const entt::entity entity = m_registry.create();
    m_registry.emplace<Name>(entity, Name{"sprite[" + std::to_string(i) + "]"});
    m_registry.emplace<Transform>(entity, transform);
    m_registry.emplace<SpriteRenderer>(entity, sprite);
    if (field.spinDegreesPerSecond != 0.0f) {
      const float direction = (i % 2 == 0) ? 1.0f : -1.0f;
      m_registry.emplace<Spin>(entity, Spin{field.spinDegreesPerSecond * direction, 0.0f, 0.0f});
    }
  }
}

// P2 场景序列化增强：显式实例列表（spriteInstances）优先于参数场。
void World::CreateSpriteInstances() {
  for (std::size_t i = 0; i < m_document.spriteInstances.size(); ++i) {
    const SpriteInstanceDesc& desc = m_document.spriteInstances[i];
    Transform transform;
    transform.position = desc.position;
    SpriteRenderer sprite;
    sprite.size = desc.size;
    sprite.rotationDeg = desc.rotationDeg;
    sprite.tint = desc.tint;
    sprite.uvMin = desc.uvMin;
    sprite.uvMax = desc.uvMax;
    sprite.atlas = 0;
    sprite.layer = static_cast<std::uint8_t>(desc.layer > 255u ? 255u : desc.layer);
    sprite.worldSpace = true;
    const entt::entity entity = m_registry.create();
    m_registry.emplace<Name>(
        entity, Name{desc.name.empty() ? "sprite[" + std::to_string(i) + "]" : desc.name});
    m_registry.emplace<Transform>(entity, transform);
    m_registry.emplace<SpriteRenderer>(entity, sprite);
    if (desc.spinDegreesPerSecond != 0.0f) {
      m_registry.emplace<Spin>(entity, Spin{desc.spinDegreesPerSecond, 0.0f, 0.0f});
    }
  }
}

bool World::Load(const std::string& scenePath, rhi::IRHI& rhi, render::Renderer& renderer) {
  (void)rhi;
  std::string error;
  SceneDocument document;
  if (!LoadSceneDocument(scenePath, &document, &error)) {
    std::fprintf(stderr, "stratum: 场景读取失败 (%s): %s\n", scenePath.c_str(), error.c_str());
    return false;
  }

  Clear();
  m_document = document;
  m_scenePath = scenePath;
  m_hudText = document.hudText;
  m_camera.Configure(document.camera.position, document.camera.target, document.camera.fovY, 16.0f / 9.0f,
                     document.camera.nearZ, document.camera.farZ);
  m_moveSpeed = document.camera.moveSpeed;

  m_lighting = render::Lighting{};
  m_lighting.count = static_cast<std::uint32_t>(std::min<std::size_t>(document.lights.size(), 3));
  m_lighting.ambient = document.lights.empty() ? 0.18f : document.lights[0].ambient;
  for (std::uint32_t i = 0; i < m_lighting.count; ++i) {
    const LightDesc& source = document.lights[i];
    m_lighting.lights[i].direction = source.direction;
    m_lighting.lights[i].color = source.color;
    m_lighting.lights[i].intensity = source.intensity;
  }
  if (m_lighting.count == 0) {
    m_lighting.count = 1;
    m_lighting.lights[0] = render::DirectionalLight{};
  }

  const std::string directory = stratum::asset::DirectoryOf(scenePath);
  std::map<std::string, stratum::asset::Mesh> meshCache;
  for (std::size_t i = 0; i < document.meshes.size(); ++i) {
    const MeshInstanceDesc& desc = document.meshes[i];
    if (desc.gltf.empty()) {
      std::fprintf(stderr, "stratum: mesh[%zu] 缺少 gltf 路径\n", i);
      return false;
    }
    auto found = meshCache.find(desc.gltf);
    if (found == meshCache.end()) {
      stratum::asset::Mesh mesh;
      if (!stratum::asset::LoadGltf(directory + desc.gltf, &mesh, &error)) {
        std::fprintf(stderr, "stratum: gltf 模型装载失败 (%s): %s\n", (directory + desc.gltf).c_str(),
                     error.c_str());
        return false;
      }
      found = meshCache.emplace(desc.gltf, std::move(mesh)).first;
    }
    CreateMeshEntity(desc, found->second, "mesh[" + std::to_string(i) + "]", renderer);
  }
  if (m_document.spriteInstances.empty()) {
    CreateSpriteEntities();
  } else {
    CreateSpriteInstances();
  }

  std::printf(
      "stratum: scene=%s camera=(%.2f,%.2f,%.2f) meshes=%zu sprites=%zu lights=%u hud=%zu\n",
      scenePath.c_str(), static_cast<double>(document.camera.position.x),
      static_cast<double>(document.camera.position.y), static_cast<double>(document.camera.position.z),
      MeshCount(), SpriteCount(), m_lighting.count, m_hudText.size());
  return true;
}

std::size_t World::MeshCount() const { return m_registry.view<MeshRenderer>().size(); }

std::size_t World::SpriteCount() const { return m_registry.view<SpriteRenderer>().size(); }

std::size_t World::EntityCount() const { return m_registry.view<Name>().size(); }

std::vector<entt::entity> World::Entities() const {
  std::vector<entt::entity> entities;
  const auto view = m_registry.view<Name>();
  entities.reserve(view.size());
  for (const entt::entity entity : view) entities.push_back(entity);
  std::sort(entities.begin(), entities.end(), [](entt::entity a, entt::entity b) {
    return static_cast<std::uint32_t>(a) < static_cast<std::uint32_t>(b);
  });
  return entities;
}

std::string World::EntityName(entt::entity entity) const {
  const Name* name = m_registry.try_get<Name>(entity);
  return name != nullptr ? name->value : std::string("entity");
}

std::string World::EntityType(entt::entity entity) const {
  if (m_registry.all_of<MeshRenderer>(entity)) return "Mesh";
  if (m_registry.all_of<SpriteRenderer>(entity)) return "Sprite";
  return "Entity";
}

bool World::GetTransform(entt::entity entity, Transform* out) const {
  const Transform* transform = m_registry.try_get<Transform>(entity);
  if (transform == nullptr || out == nullptr) return false;
  *out = *transform;
  return true;
}

bool World::SetTransform(entt::entity entity, const Transform& transform) {
  Transform* target = m_registry.try_get<Transform>(entity);
  if (target == nullptr) return false;
  *target = transform;
  return true;
}

bool World::GetSprite(entt::entity entity, SpriteRenderer* out) const {
  const SpriteRenderer* sprite = m_registry.try_get<SpriteRenderer>(entity);
  if (sprite == nullptr || out == nullptr) return false;
  *out = *sprite;
  return true;
}

bool World::SetSprite(entt::entity entity, const SpriteRenderer& sprite) {
  SpriteRenderer* target = m_registry.try_get<SpriteRenderer>(entity);
  if (target == nullptr) return false;
  *target = sprite;
  return true;
}

bool World::GetMesh(entt::entity entity, MeshInstanceDesc* out) const {
  const MeshRenderer* mesh = m_registry.try_get<MeshRenderer>(entity);
  const Transform* transform = m_registry.try_get<Transform>(entity);
  if (mesh == nullptr || transform == nullptr || out == nullptr) return false;
  out->gltf = mesh->sourceGltf;
  out->position = transform->position;
  out->rotationY = transform->rotationYDeg;
  out->scale = transform->scale;
  return true;
}

entt::entity World::SpawnMesh(const MeshInstanceDesc& desc, const std::string& name,
                              render::Renderer& renderer) {
  if (desc.gltf.empty()) return entt::null;
  stratum::asset::Mesh mesh;
  std::string error;
  if (!stratum::asset::LoadGltf(stratum::asset::DirectoryOf(m_scenePath) + desc.gltf, &mesh, &error)) {
    std::fprintf(stderr, "stratum: SpawnMesh 装载失败 (%s): %s\n", desc.gltf.c_str(), error.c_str());
    return entt::null;
  }
  return CreateMeshEntity(desc, mesh, name, renderer);
}

entt::entity World::SpawnSprite(const SpriteInstanceDesc& desc) {
  Transform transform;
  transform.position = desc.position;
  SpriteRenderer sprite;
  sprite.size = desc.size;
  sprite.rotationDeg = desc.rotationDeg;
  sprite.tint = desc.tint;
  sprite.uvMin = desc.uvMin;
  sprite.uvMax = desc.uvMax;
  sprite.atlas = 0;
  sprite.layer = static_cast<std::uint8_t>(desc.layer > 255u ? 255u : desc.layer);
  sprite.worldSpace = true;
  const entt::entity entity = m_registry.create();
  m_registry.emplace<Name>(entity, Name{desc.name.empty() ? "sprite" : desc.name});
  m_registry.emplace<Transform>(entity, transform);
  m_registry.emplace<SpriteRenderer>(entity, sprite);
  if (desc.spinDegreesPerSecond != 0.0f) {
    m_registry.emplace<Spin>(entity, Spin{desc.spinDegreesPerSecond, 0.0f, 0.0f});
  }
  return entity;
}

bool World::DestroyEntity(entt::entity entity) {
  if (entity == entt::null || !m_registry.valid(entity)) return false;
  m_registry.destroy(entity);
  return true;
}

entt::entity World::DuplicateEntity(entt::entity entity) {
  if (entity == entt::null || !m_registry.valid(entity)) return entt::null;
  const entt::entity copy = m_registry.create();
  if (const Transform* transform = m_registry.try_get<Transform>(entity)) {
    Transform duplicated = *transform;
    duplicated.position.x += 1.0f;
    m_registry.emplace<Transform>(copy, duplicated);
  } else {
    m_registry.emplace<Transform>(copy, Transform{});
  }
  if (const Name* name = m_registry.try_get<Name>(entity)) {
    m_registry.emplace<Name>(copy, Name{name->value + "-copy"});
  } else {
    m_registry.emplace<Name>(copy, Name{"entity-copy"});
  }
  if (const MeshRenderer* mesh = m_registry.try_get<MeshRenderer>(entity)) {
    m_registry.emplace<MeshRenderer>(copy, *mesh);
  }
  if (const SpriteRenderer* sprite = m_registry.try_get<SpriteRenderer>(entity)) {
    m_registry.emplace<SpriteRenderer>(copy, *sprite);
  }
  if (const Spin* spin = m_registry.try_get<Spin>(entity)) {
    m_registry.emplace<Spin>(copy, *spin);
  }
  return copy;
}

void World::FixedUpdate(float fixedDt) {
  const auto spinners = m_registry.view<Spin>();
  spinners.each([fixedDt](Spin& spin) {
    spin.previousDeg = spin.currentDeg;
    spin.currentDeg += spin.degreesPerSecond * fixedDt;
  });
}

bool World::Save(const std::string& path, std::string* error) const {  SceneDocument document = m_document;
  document.hudText = m_hudText;
  // P2 编辑器增强：相机与光照可能已在 Inspector 中改过，保存时同步回文档。
  // FOV 无法直接从 Camera3D 读取，用投影矩阵反推：P[1][1] = 1 / tan(fovY/2)。
  const glm::mat4 projection = m_camera.Projection();
  document.camera.position = m_camera.Eye();
  document.camera.target = m_camera.Eye() + m_camera.Forward();
  document.camera.fovY = glm::degrees(2.0f * std::atan(1.0f / projection[1][1]));
  document.camera.nearZ = m_camera.Near();
  document.camera.farZ = m_camera.Far();
  document.camera.moveSpeed = m_moveSpeed;
  document.lights.clear();
  for (std::uint32_t i = 0; i < m_lighting.count && i < 3; ++i) {
    LightDesc light;
    light.direction = m_lighting.lights[i].direction;
    light.color = m_lighting.lights[i].color;
    light.intensity = m_lighting.lights[i].intensity;
    light.ambient = m_lighting.ambient;
    document.lights.push_back(light);
  }
  document.meshes.clear();
  std::vector<entt::entity> meshes = Entities();
  for (const entt::entity entity : meshes) {
    const MeshRenderer* renderer = m_registry.try_get<MeshRenderer>(entity);
    const Transform* transform = m_registry.try_get<Transform>(entity);
    if (renderer == nullptr || transform == nullptr) continue;
    MeshInstanceDesc desc;
    desc.gltf = renderer->sourceGltf;
    desc.position = transform->position;
    desc.rotationY = transform->rotationYDeg;
    desc.scale = transform->scale;
    document.meshes.push_back(desc);
  }
  // P2 场景序列化增强：逐实体保存 sprite，编辑器的单实体修改不再丢失。
  // 顺序与 Entities()（实体 ID 升序 = 创建顺序）一致，保证 Save→Load→Save 逐字节稳定。
  document.spriteInstances.clear();
  for (const entt::entity entity : Entities()) {
    const SpriteRenderer* sprite = m_registry.try_get<SpriteRenderer>(entity);
    const Transform* transform = m_registry.try_get<Transform>(entity);
    if (sprite == nullptr || transform == nullptr) continue;
    SpriteInstanceDesc desc;
    desc.name = EntityName(entity);
    desc.position = transform->position;
    desc.size = sprite->size;
    desc.rotationDeg = sprite->rotationDeg;
    desc.tint = sprite->tint;
    desc.uvMin = sprite->uvMin;
    desc.uvMax = sprite->uvMax;
    desc.layer = sprite->layer;
    if (const Spin* spin = m_registry.try_get<Spin>(entity)) {
      desc.spinDegreesPerSecond = spin->degreesPerSecond;
    }
    document.spriteInstances.push_back(desc);
  }
  return SaveSceneDocument(path, document, error);
}

bool World::EntityAabb(entt::entity entity, glm::vec3* min, glm::vec3* max) const {
  if (min == nullptr || max == nullptr || entity == entt::null || !m_registry.valid(entity)) return false;
  const Transform* transform = m_registry.try_get<Transform>(entity);
  if (transform == nullptr) return false;
  if (const MeshRenderer* mesh = m_registry.try_get<MeshRenderer>(entity)) {
    TransformBounds(mesh->gpu.bounds, transform->Matrix(), min, max);
    return true;
  }
  if (const SpriteRenderer* sprite = m_registry.try_get<SpriteRenderer>(entity)) {
    const glm::vec3 half(sprite->size.x * 0.5f, sprite->size.y * 0.5f, 0.02f);
    *min = transform->position - half;
    *max = transform->position + half;
    return true;
  }
  *min = transform->position - glm::vec3(0.25f);
  *max = transform->position + glm::vec3(0.25f);
  return true;
}

void World::Extract(render::RenderQueue& queue, render::Renderer& renderer, render::SpriteBatch& sprites) {
  Extract(m_camera, queue, renderer, sprites);
}

void World::Extract(const render::Camera3D& camera, render::RenderQueue& queue, render::Renderer& renderer,
                    render::SpriteBatch& sprites) {
  const glm::mat4 view = camera.View();
  const Frustum frustum = BuildFrustum(camera.ViewProjection());
  const auto meshView = m_registry.view<Transform, MeshRenderer>();
  meshView.each([&](const entt::entity entity, const Transform& transform, MeshRenderer& meshRenderer) {
    const Spin* spin = m_registry.try_get<Spin>(entity);
    Transform effective = transform;
    effective.rotationYDeg += InterpolatedSpin(spin, m_interpolationAlpha);
    const glm::mat4 model = effective.Matrix();
    glm::vec3 worldMin(0.0f);
    glm::vec3 worldMax(0.0f);
    TransformBounds(meshRenderer.gpu.bounds, model, &worldMin, &worldMax);
    if (!AabbVisible(frustum, worldMin, worldMax)) return;
    const glm::vec3 worldCenter = (worldMin + worldMax) * 0.5f;
    const std::uint32_t depth = DepthFor(camera, view, worldCenter);
    for (std::size_t i = 0; i < meshRenderer.mesh.subMeshes.size(); ++i) {
      const stratum::asset::SubMesh& subMesh = meshRenderer.mesh.subMeshes[i];
      render::DrawCmd cmd;
      cmd.pipeline = renderer.MeshPipeline();
      cmd.vertexBuffer = meshRenderer.gpu.vertexBuffer;
      cmd.draw.indexBuffer = meshRenderer.gpu.indexBuffer;
      cmd.draw.indexCount = subMesh.indexCount;
      cmd.draw.firstIndex = subMesh.firstIndex;
      cmd.hasPush = true;
      std::memcpy(cmd.push.model, glm::value_ptr(model), sizeof(cmd.push.model));
      const glm::vec4 color = i < meshRenderer.gpu.subMeshColors.size() ? meshRenderer.gpu.subMeshColors[i]
                                                                        : glm::vec4(1.0f);
      cmd.push.baseColor[0] = color.r;
      cmd.push.baseColor[1] = color.g;
      cmd.push.baseColor[2] = color.b;
      cmd.push.baseColor[3] = color.a;
      queue.Submit(rhi::layer::kOpaque3D, render::Renderer::kMeshMaterial, depth, cmd);
    }
  });

  const auto spriteView = m_registry.view<Transform, SpriteRenderer>();
  spriteView.each([&](const entt::entity entity, const Transform& transform, SpriteRenderer& sprite) {
    if (!sprite.worldSpace) return;
    const Spin* spin = m_registry.try_get<Spin>(entity);
    const float spinDegrees = InterpolatedSpin(spin, m_interpolationAlpha);
    sprites.AddWorldSprite(sprite.layer, sprite.atlas, transform.position,
                           sprite.size * glm::vec2(transform.scale.x, transform.scale.y),
                           transform.rotationYDeg + sprite.rotationDeg + spinDegrees, sprite.tint,
                           sprite.uvMin, sprite.uvMax);
  });
}

}  // namespace stratum::scene
