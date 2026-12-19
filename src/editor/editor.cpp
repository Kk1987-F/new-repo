// P1 编辑器实现：ImGui docking 五面板 + 选中联动 + Scene View 俯视图。
#include "stratum/editor/editor.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <string>

#include <GLFW/glfw3.h>
#include <imgui.h>
#include <imgui_internal.h>
#include <imgui_impl_glfw.h>
#include <imgui_impl_opengl3.h>

#include "stratum/render/camera.h"
#include "stratum/render/post_process.h"
#include "stratum/render/renderer.h"
#include "stratum/scene/world.h"

namespace stratum::editor {
namespace {

constexpr char kEditorScenePath[] = "assets/scene_editor.json";

entt::entity FirstMesh(const scene::World& world) {
  for (const entt::entity entity : world.Entities()) {
    if (world.EntityType(entity) == "Mesh") return entity;
  }
  return entt::null;
}

// Camera3D 只暴露 Near/Far/Eye/Yaw/Pitch，FOV 需要从投影矩阵反推：P[1][1] = 1 / tan(fovY/2)。
float FovYDeg(const render::Camera3D& camera) {
  const glm::mat4 projection = camera.Projection();
  return glm::degrees(2.0f * std::atan(1.0f / projection[1][1]));
}

// P[1][1] / P[0][0] == aspect，写回相机时用它保持宽高比不变。
float AspectOf(const render::Camera3D& camera) {
  const glm::mat4 projection = camera.Projection();
  return projection[1][1] / projection[0][0];
}

std::string Lowered(std::string text) {
  for (char& c : text) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
  return text;
}

bool MatchesFilter(const std::string& haystack, const char* filter) {
  if (filter == nullptr || *filter == '\0') return true;
  return Lowered(haystack).find(Lowered(filter)) != std::string::npos;
}

}  // namespace

bool Editor::Initialize(void* nativeWindow, scene::World& world, render::Renderer& renderer, rhi::IRHI& rhi,
                        const std::string& iniPath) {
  m_world = &world;
  m_renderer = &renderer;
  m_rhi = &rhi;
  m_iniPath = iniPath;
  const std::filesystem::path iniParent = std::filesystem::path(m_iniPath).parent_path();
  if (!iniParent.empty()) std::filesystem::create_directories(iniParent);
  m_needDefaultLayout = !std::filesystem::exists(m_iniPath);

  IMGUI_CHECKVERSION();
  ImGui::CreateContext();
  ImGuiIO& io = ImGui::GetIO();
  io.ConfigFlags |= ImGuiConfigFlags_DockingEnable;
  io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
  io.IniFilename = m_iniPath.c_str();
  ImGui::StyleColorsDark();
  ImGuiStyle& style = ImGui::GetStyle();
  style.WindowRounding = 4.0f;
  style.FrameRounding = 3.0f;
  style.GrabRounding = 3.0f;
  style.WindowPadding = ImVec2(8.0f, 8.0f);

  if (!ImGui_ImplGlfw_InitForOpenGL(static_cast<GLFWwindow*>(nativeWindow), true)) {
    std::fprintf(stderr, "stratum/editor: ImGui_ImplGlfw_InitForOpenGL failed\n");
    ImGui::DestroyContext();
    return false;
  }
  if (!ImGui_ImplOpenGL3_Init("#version 460")) {
    std::fprintf(stderr, "stratum/editor: ImGui_ImplOpenGL3_Init failed\n");
    ImGui_ImplGlfw_Shutdown();
    ImGui::DestroyContext();
    return false;
  }
  m_initialized = true;
  // P2 编辑器增强：记录加载时的相机状态，供 Inspector 的 Reset Camera 使用。
  SyncCameraFields();
  m_homeEye = m_editEye;
  m_homeYaw = m_editYaw;
  m_homePitch = m_editPitch;
  m_homeFovY = m_editFovY;
  m_homeNear = m_editNear;
  m_homeFar = m_editFar;
  Log("Editor initialized (docking, 5 panels)");
  return true;
}

void Editor::Shutdown() {
  if (!m_initialized) return;
  ImGui::SaveIniSettingsToDisk(m_iniPath.c_str());
  ImGui_ImplOpenGL3_Shutdown();
  ImGui_ImplGlfw_Shutdown();
  ImGui::DestroyContext();
  m_initialized = false;
}

void Editor::BeginFrame() {
  if (!m_initialized) return;
  ImGui_ImplOpenGL3_NewFrame();
  ImGui_ImplGlfw_NewFrame();
  ImGui::NewFrame();
}

void Editor::Log(const std::string& message) {
  m_log.push_back(message);
  if (m_log.size() > 64) m_log.erase(m_log.begin());
}

void Editor::BuildDefaultLayout(unsigned int dockId) {
  ImGui::DockBuilderRemoveNode(dockId);
  ImGui::DockBuilderAddNode(dockId, ImGuiDockNodeFlags_DockSpace);
  ImGui::DockBuilderSetNodeSize(dockId, ImGui::GetMainViewport()->WorkSize);

  ImGuiID main = dockId;
  const ImGuiID left = ImGui::DockBuilderSplitNode(main, ImGuiDir_Left, 0.18f, nullptr, &main);
  ImGuiID right = ImGui::DockBuilderSplitNode(main, ImGuiDir_Right, 0.34f, nullptr, &main);
  const ImGuiID bottom = ImGui::DockBuilderSplitNode(main, ImGuiDir_Down, 0.26f, nullptr, &main);
  const ImGuiID rightTop = ImGui::DockBuilderSplitNode(right, ImGuiDir_Up, 0.52f, nullptr, &right);
  ImGui::DockBuilderDockWindow("Hierarchy", left);
  ImGui::DockBuilderDockWindow("Inspector", rightTop);
  ImGui::DockBuilderDockWindow("Scene View", right);
  ImGui::DockBuilderDockWindow("Game View", right);
  ImGui::DockBuilderDockWindow("Console + Stats", bottom);
  ImGui::DockBuilderFinish(dockId);
}

void Editor::Draw(const rhi::Stats& lastStats, double sortMicros, float fps) {
  if (!m_initialized) return;
  m_stats = lastStats;
  m_sortMicros = sortMicros;
  m_fps = fps;

  const ImGuiID dockId =
      ImGui::DockSpaceOverViewport(0, ImGui::GetMainViewport(), ImGuiDockNodeFlags_PassthruCentralNode);
  if (!m_layoutBuilt) {
    if (m_needDefaultLayout) BuildDefaultLayout(dockId);
    m_layoutBuilt = true;
    ImGui::SaveIniSettingsToDisk(m_iniPath.c_str());
  }

  DrawHierarchy();
  DrawInspector();
  DrawSceneView();
  DrawGameView();
  DrawConsole();
}

void Editor::SyncEditFields() {
  scene::Transform transform;
  if (m_selected != entt::null && m_world->GetTransform(m_selected, &transform)) {
    m_editPosition = transform.position;
    m_editRotation = transform.rotationYDeg;
    m_editScale = transform.scale;
    m_editEntity = m_selected;
  } else {
    m_editEntity = entt::null;
  }
}

void Editor::DrawHierarchy() {
  if (!ImGui::Begin("Hierarchy", &m_showHierarchy)) {
    ImGui::End();
    return;
  }
  if (ImGui::Button("Instantiate Prefab")) {
    entt::entity source = m_selected;
    if (source == entt::null || m_world->EntityType(source) != "Mesh") source = FirstMesh(*m_world);
    if (source != entt::null) {
      const entt::entity copy = m_world->DuplicateEntity(source);
      if (copy != entt::null) {
        m_selected = copy;
        SyncEditFields();
        Log("Prefab instantiated: " + m_world->EntityName(copy));
      }
    }
  }
  ImGui::SameLine();
  if (ImGui::Button("Delete") && m_selected != entt::null) {
    const std::string name = m_world->EntityName(m_selected);
    if (m_world->DestroyEntity(m_selected)) {
      Log("Deleted: " + name);
      m_selected = entt::null;
      m_editEntity = entt::null;
    }
  }
  ImGui::Separator();
  // P2 编辑器增强：按名字/类型做大小写不敏感的过滤。
  ImGui::SetNextItemWidth(-1.0f);
  ImGui::InputTextWithHint("##entity_filter", "filter name / type", m_hierarchyFilter,
                           sizeof(m_hierarchyFilter));
  std::size_t visible = 0;
  ImGui::BeginChild("##entity_list", ImVec2(0.0f, 0.0f), false);
  for (const entt::entity entity : m_world->Entities()) {
    const std::string name = m_world->EntityName(entity);
    const std::string type = m_world->EntityType(entity);
    if (!MatchesFilter(name + " " + type, m_hierarchyFilter)) continue;
    ++visible;
    const std::string label = name + "  [" + type + "]" +
                              "##" + std::to_string(static_cast<std::uint32_t>(entity));
    if (ImGui::Selectable(label.c_str(), entity == m_selected)) {
      m_selected = entity;
      SyncEditFields();
    }
  }
  ImGui::EndChild();
  ImGui::TextDisabled("Entities: %zu  shown: %zu", m_world->Entities().size(), visible);
  ImGui::End();
}

void Editor::DrawInspector() {
  if (!ImGui::Begin("Inspector", &m_showInspector)) {
    ImGui::End();
    return;
  }
  if (m_selected == entt::null) {
    ImGui::TextDisabled("Select an entity in Hierarchy");
  } else {
    if (m_editEntity != m_selected) SyncEditFields();
    ImGui::Text("%s  [%s]", m_world->EntityName(m_selected).c_str(),
                m_world->EntityType(m_selected).c_str());

    if (ImGui::CollapsingHeader("Transform", ImGuiTreeNodeFlags_DefaultOpen)) {
      bool changed = false;
      changed |= ImGui::DragFloat3("Position", &m_editPosition.x, 0.05f, -100.0f, 100.0f, "%.2f");
      changed |= ImGui::DragFloat("Rotation Y", &m_editRotation, 0.5f, -360.0f, 360.0f, "%.1f");
      changed |= ImGui::DragFloat3("Scale", &m_editScale.x, 0.02f, 0.01f, 20.0f, "%.2f");
      if (changed) {
        scene::Transform transform;
        transform.position = m_editPosition;
        transform.rotationYDeg = m_editRotation;
        transform.scale = m_editScale;
        m_world->SetTransform(m_selected, transform);
      }
      scene::Transform transform;
      if (m_world->GetTransform(m_selected, &transform)) {
        const glm::mat4 matrix = transform.Matrix();
        ImGui::Text("World translation: %.3f, %.3f, %.3f", static_cast<double>(matrix[3][0]),
                    static_cast<double>(matrix[3][1]), static_cast<double>(matrix[3][2]));
      }
    }

    // P2 编辑器增强：世界空间 2D 的可见属性（旋转走 SpriteRenderer，而不是 Transform 的 Y 旋转）。
    scene::SpriteRenderer sprite;
    if (m_world->GetSprite(m_selected, &sprite) &&
        ImGui::CollapsingHeader("Sprite", ImGuiTreeNodeFlags_DefaultOpen)) {
      bool changed = false;
      changed |= ImGui::DragFloat2("Size", &sprite.size.x, 0.02f, 0.01f, 50.0f, "%.2f");
      changed |= ImGui::DragFloat("Rotation", &sprite.rotationDeg, 0.5f, -360.0f, 360.0f, "%.1f");
      changed |= ImGui::ColorEdit4("Tint", &sprite.tint.x);
      changed |= ImGui::DragFloat2("UV Min", &sprite.uvMin.x, 0.005f, 0.0f, 1.0f, "%.3f");
      changed |= ImGui::DragFloat2("UV Max", &sprite.uvMax.x, 0.005f, 0.0f, 1.0f, "%.3f");
      int layer = static_cast<int>(sprite.layer);
      if (ImGui::DragInt("Layer", &layer, 1, 0, 255)) {
        sprite.layer = static_cast<std::uint8_t>(layer);
        changed = true;
      }
      if (changed) m_world->SetSprite(m_selected, sprite);
    }
  }

  DrawCameraSection();
  DrawLightingSection();
  DrawPostFxSection();

  ImGui::Separator();
  if (ImGui::Button("Save Scene")) {
    std::string error;
    if (m_world->Save(kEditorScenePath, &error)) {
      Log(std::string("Scene saved: ") + kEditorScenePath);
    } else {
      Log("Save failed: " + error);
    }
  }
  ImGui::SameLine();
  if (ImGui::Button("Load Scene")) {
    if (std::filesystem::exists(kEditorScenePath)) {
      if (m_world->Load(kEditorScenePath, *m_rhi, *m_renderer)) {
        m_selected = entt::null;
        m_editEntity = entt::null;
        SyncCameraFields();
        Log(std::string("Scene loaded: ") + kEditorScenePath);
      } else {
        Log("Load failed");
      }
    } else {
      Log("No saved scene yet");
    }
  }
  ImGui::End();
}

void Editor::SyncCameraFields() {
  const render::Camera3D& camera = m_world->Camera();
  m_editEye = camera.Eye();
  m_editYaw = camera.YawDeg();
  m_editPitch = camera.PitchDeg();
  m_editFovY = FovYDeg(camera);
  m_editNear = camera.Near();
  m_editFar = camera.Far();
}

void Editor::ApplyCameraFields() {
  render::Camera3D& camera = m_world->Camera();
  const float aspect = AspectOf(camera);
  const float yaw = glm::radians(m_editYaw);
  const float pitch = glm::radians(m_editPitch);
  const float cp = std::cos(pitch);
  // 与 Camera3D::Forward() 同一套球坐标，保证写回后朝向与显示一致。
  const glm::vec3 forward(cp * std::sin(yaw), std::sin(pitch), -cp * std::cos(yaw));
  camera.Configure(m_editEye, m_editEye + forward, m_editFovY, aspect, m_editNear, m_editFar);
}

void Editor::DrawCameraSection() {
  if (!ImGui::CollapsingHeader("Camera", ImGuiTreeNodeFlags_DefaultOpen)) return;
  SyncCameraFields();
  bool changed = false;
  changed |= ImGui::DragFloat3("Eye", &m_editEye.x, 0.05f, -200.0f, 200.0f, "%.2f");
  changed |= ImGui::DragFloat("Yaw", &m_editYaw, 0.5f, -360.0f, 360.0f, "%.1f");
  changed |= ImGui::DragFloat("Pitch", &m_editPitch, 0.5f, -89.0f, 89.0f, "%.1f");
  changed |= ImGui::DragFloat("FOV Y", &m_editFovY, 0.2f, 10.0f, 120.0f, "%.1f");
  changed |= ImGui::DragFloat("Near", &m_editNear, 0.005f, 0.01f, 10.0f, "%.3f");
  changed |= ImGui::DragFloat("Far", &m_editFar, 1.0f, 1.0f, 5000.0f, "%.1f");
  if (changed) {
    if (m_editFar <= m_editNear + 0.01f) m_editFar = m_editNear + 0.01f;
    ApplyCameraFields();
  }
  if (ImGui::Button("Reset Camera")) {
    m_editEye = m_homeEye;
    m_editYaw = m_homeYaw;
    m_editPitch = m_homePitch;
    m_editFovY = m_homeFovY;
    m_editNear = m_homeNear;
    m_editFar = m_homeFar;
    ApplyCameraFields();
    Log("Camera reset to load-time state");
  }
  ImGui::SameLine();
  ImGui::TextDisabled("aspect %.3f", static_cast<double>(AspectOf(m_world->Camera())));
}

void Editor::DrawLightingSection() {
  if (!ImGui::CollapsingHeader("Lighting", ImGuiTreeNodeFlags_DefaultOpen)) return;
  render::Lighting& lighting = m_world->MutableLights();
  ImGui::DragFloat("Ambient", &lighting.ambient, 0.005f, 0.0f, 2.0f, "%.3f");
  int count = static_cast<int>(lighting.count);
  if (ImGui::SliderInt("Lights", &count, 0, 3)) {
    lighting.count = static_cast<std::uint32_t>(count < 0 ? 0 : count);
  }
  for (std::uint32_t i = 0; i < lighting.count && i < 3; ++i) {
    ImGui::PushID(static_cast<int>(i));
    ImGui::Text("Light %u", i);
    ImGui::DragFloat3("Direction", &lighting.lights[i].direction.x, 0.02f, -1.0f, 1.0f, "%.2f");
    ImGui::ColorEdit3("Color", &lighting.lights[i].color.x);
    ImGui::DragFloat("Intensity", &lighting.lights[i].intensity, 0.02f, 0.0f, 8.0f, "%.2f");
    ImGui::PopID();
  }
}

void Editor::DrawPostFxSection() {
  if (!ImGui::CollapsingHeader("Post FX", ImGuiTreeNodeFlags_DefaultOpen)) return;
  if (m_postProcess == nullptr) {
    ImGui::TextDisabled("Post FX disabled (--post=off)");
    return;
  }
  render::PostProcessParams params = m_postProcess->Params();
  bool changed = false;
  changed |= ImGui::DragFloat("Bloom Threshold", &params.bloomThreshold, 0.01f, 0.0f, 4.0f, "%.2f");
  changed |= ImGui::DragFloat("Bloom Intensity", &params.bloomIntensity, 0.01f, 0.0f, 4.0f, "%.2f");
  changed |= ImGui::DragFloat("Exposure", &params.exposure, 0.01f, 0.05f, 8.0f, "%.2f");
  changed |= ImGui::Checkbox("FXAA", &params.fxaa);
  if (changed) m_postProcess->SetParams(params);
  if (ImGui::Button("Reset Post FX")) {
    m_postProcess->SetParams(render::PostProcessParams{});
    Log("Post FX reset to defaults");
  }
}

void Editor::DrawSceneView() {
  if (!ImGui::Begin("Scene View", &m_showSceneView, ImGuiWindowFlags_NoScrollbar)) {
    ImGui::End();
    return;
  }
  const ImVec2 available = ImGui::GetContentRegionAvail();
  if (available.x < 32.0f || available.y < 32.0f) {
    ImGui::End();
    return;
  }
  const ImVec2 origin = ImGui::GetCursorScreenPos();
  ImGui::InvisibleButton("##scene_canvas", available);
  ImDrawList* draw = ImGui::GetWindowDrawList();
  const ImVec2 end(origin.x + available.x, origin.y + available.y);
  draw->AddRectFilled(origin, end, IM_COL32(14, 18, 24, 255));

  constexpr float kMin = -12.0f;
  constexpr float kMax = 12.0f;
  const auto mapPoint = [&](const glm::vec3& point) {
    const float u = (point.x - kMin) / (kMax - kMin);
    const float v = (point.z - kMin) / (kMax - kMin);
    return ImVec2(origin.x + u * available.x, origin.y + v * available.y);
  };
  for (int i = 0; i <= 12; ++i) {
    const float t = static_cast<float>(i) / 12.0f;
    const float x = kMin + (kMax - kMin) * t;
    const float z = kMin + (kMax - kMin) * t;
    draw->AddLine(mapPoint({x, 0.0f, kMin}), mapPoint({x, 0.0f, kMax}), IM_COL32(38, 46, 58, 255));
    draw->AddLine(mapPoint({kMin, 0.0f, z}), mapPoint({kMax, 0.0f, z}), IM_COL32(38, 46, 58, 255));
  }

  for (const entt::entity entity : m_world->Entities()) {
    scene::Transform transform;
    if (!m_world->GetTransform(entity, &transform)) continue;
    const ImVec2 point = mapPoint(transform.position);
    const bool selected = entity == m_selected;
    if (m_world->EntityType(entity) == "Mesh") {
      const float half = selected ? 6.0f : 4.0f;
      draw->AddRectFilled(ImVec2(point.x - half, point.y - half), ImVec2(point.x + half, point.y + half),
                          selected ? IM_COL32(255, 220, 80, 255) : IM_COL32(80, 200, 180, 255));
    } else {
      draw->AddCircleFilled(point, selected ? 5.0f : 3.0f,
                            selected ? IM_COL32(255, 220, 80, 255) : IM_COL32(240, 160, 80, 255));
    }
  }

  const glm::vec3 eye = m_world->Camera().Eye();
  const glm::vec3 forward = m_world->Camera().Forward();
  const ImVec2 eyePoint = mapPoint(eye);
  draw->AddCircleFilled(eyePoint, 6.0f, IM_COL32(120, 180, 255, 255));
  draw->AddLine(eyePoint, mapPoint(eye + forward * 2.0f), IM_COL32(120, 180, 255, 200), 2.0f);
  ImGui::End();
}

void Editor::DrawGameView() {
  if (!ImGui::Begin("Game View", &m_showGameView)) {
    ImGui::End();
    return;
  }
  const ImGuiIO& io = ImGui::GetIO();
  ImGui::Text("Game View");
  ImGui::TextDisabled("Main window renders the scene; size %.0fx%.0f", static_cast<double>(io.DisplaySize.x),
                      static_cast<double>(io.DisplaySize.y));
  ImGui::Separator();
  ImGui::Text("draws=%u  passes=%u  pipes=%u", m_stats.draws, m_stats.passes, m_stats.pipelineSwitches);
  ImGui::Text("verts=%llu  items=%u", static_cast<unsigned long long>(m_stats.vertices), m_stats.queueItems);
  ImGui::Text("sort=%.2f us  fps=%.1f", m_sortMicros, static_cast<double>(m_fps));
  ImGui::End();
}

void Editor::DrawConsole() {
  if (!ImGui::Begin("Console + Stats", &m_showConsole)) {
    ImGui::End();
    return;
  }
  ImGui::Text("draws=%u passes=%u pipes=%u verts=%llu", m_stats.draws, m_stats.passes,
              m_stats.pipelineSwitches, static_cast<unsigned long long>(m_stats.vertices));
  ImGui::Text("queue items=%u  sort=%.2f us  fps=%.1f", m_stats.queueItems, m_sortMicros,
              static_cast<double>(m_fps));
  ImGui::Separator();
  ImGui::BeginChild("##console_log", ImVec2(0.0f, 0.0f), false);
  const std::size_t first = m_log.size() > 16 ? m_log.size() - 16 : 0;
  for (std::size_t i = first; i < m_log.size(); ++i) ImGui::TextUnformatted(m_log[i].c_str());
  ImGui::EndChild();
  ImGui::End();
}

void Editor::EndFrameAndRender() {
  if (!m_initialized) return;
  ImGui::Render();
  ImGui_ImplOpenGL3_RenderDrawData(ImGui::GetDrawData());
}

bool Editor::WantsMouse() const { return m_initialized && ImGui::GetIO().WantCaptureMouse; }

bool Editor::WantsKeyboard() const { return m_initialized && ImGui::GetIO().WantCaptureKeyboard; }

}  // namespace stratum::editor
