#pragma once
// §5.1 / §7：场景世界。P1：SceneDocument 装载/保存、实体查询、固定步长插值。
#include <cstdint>
#include <string>
#include <vector>

#include <glm/glm.hpp>
#include <entt/entt.hpp>

#include "stratum/render/camera.h"
#include "stratum/render/render_queue.h"
#include "stratum/render/renderer.h"
#include "stratum/render/sprite_batch.h"
#include "stratum/scene/components.h"
#include "stratum/scene/scene_document.h"

namespace stratum::scene {

class World {
 public:
  bool Load(const std::string& scenePath, rhi::IRHI& rhi, render::Renderer& renderer);

  // 3D 与世界空间 2D 的提取入口（§5.1）。屏幕层由 app 的 HUD/浮层构建后单独 Flush。
  void Extract(render::RenderQueue& queue, render::Renderer& renderer, render::SpriteBatch& sprites);
  // P2 分屏：使用指定相机提取，不改变 World 的主相机与输入。
  void Extract(const render::Camera3D& camera, render::RenderQueue& queue, render::Renderer& renderer,
               render::SpriteBatch& sprites);

  // P1：固定步长调度与渲染插值（消费者：Spin 占位系统）。
  void FixedUpdate(float fixedDt);
  void SetInterpolationAlpha(float alpha) { m_interpolationAlpha = alpha; }

  render::Camera3D& Camera() { return m_camera; }
  const render::Camera3D& Camera() const { return m_camera; }
  const render::Lighting& Lights() const { return m_lighting; }
  // 编辑器增强（P2）：光照可写，改动下一帧即生效（UploadFrameConstants 每帧读取）。
  render::Lighting& MutableLights() { return m_lighting; }
  float MoveSpeed() const { return m_moveSpeed; }
  std::string HudText() const { return m_hudText; }

  std::size_t MeshCount() const;
  std::size_t SpriteCount() const;
  std::size_t EntityCount() const;

  // 编辑器接口（P1）。
  std::vector<entt::entity> Entities() const;
  std::string EntityName(entt::entity entity) const;
  std::string EntityType(entt::entity entity) const;
  bool GetTransform(entt::entity entity, Transform* out) const;
  bool SetTransform(entt::entity entity, const Transform& transform);
  // 编辑器增强（P2）：世界空间 2D 的尺寸/旋转/着色/UV/layer 可直接编辑。
  bool GetSprite(entt::entity entity, SpriteRenderer* out) const;
  bool SetSprite(entt::entity entity, const SpriteRenderer& sprite);
  // 编辑器：mesh 实体的完整描述（源 gltf + Transform），用于复制/撤销删除。
  bool GetMesh(entt::entity entity, MeshInstanceDesc* out) const;
  bool DestroyEntity(entt::entity entity);
  entt::entity DuplicateEntity(entt::entity entity);
  // 编辑器增强：按描述直接生成实体（撤销删除、粘贴、资源面板实例化用）。
  entt::entity SpawnMesh(const MeshInstanceDesc& desc, const std::string& name, render::Renderer& renderer);
  entt::entity SpawnSprite(const SpriteInstanceDesc& desc);
  bool Save(const std::string& path, std::string* error) const;

  // P2 调试绘制：实体世界空间 AABB（mesh 用局部 bounds 变换，sprite 用尺寸近似）。
  bool EntityAabb(entt::entity entity, glm::vec3* min, glm::vec3* max) const;

 private:
  std::uint32_t DepthFor(const render::Camera3D& camera, const glm::mat4& view,
                         const glm::vec3& worldPosition) const;
  void Clear();
  entt::entity CreateMeshEntity(const MeshInstanceDesc& desc, const stratum::asset::Mesh& mesh,
                                const std::string& name, render::Renderer& renderer);
  void CreateSpriteEntities();
  void CreateSpriteInstances();

  entt::registry m_registry;
  render::Camera3D m_camera;
  render::Lighting m_lighting;
  SceneDocument m_document;
  std::string m_scenePath;
  float m_moveSpeed = 5.0f;
  float m_interpolationAlpha = 1.0f;
  std::string m_hudText;
};

}  // namespace stratum::scene
