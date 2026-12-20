// P1 编辑器实现：ImGui docking 五面板 + 选中联动 + Scene View 俯视图。
#include "stratum/editor/editor.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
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

// 每种语言一份 ini：窗口标题本地化后 ImGui 的 ini 键不同，避免互相覆盖布局。
std::string IniPathForLanguage(const std::string& base, Language language) {
  if (language != Language::Chinese) return base;
  const std::filesystem::path path(base);
  return (path.parent_path() / (path.stem().string() + "_zh" + path.extension().string())).string();
}

// 窗口标题改为 "显示名###稳定ID" 后，旧 ini（键为 "Hierarchy"）里的停靠信息不再适用，
// 会出现面板脱坞浮窗。检测到旧格式时按新 ID 重建默认布局。
bool LayoutUsesStableIds(const std::string& iniPath) {
  std::ifstream file(iniPath, std::ios::binary);
  if (!file) return false;
  const std::string text((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
  return text.find("[Window][###Hierarchy]") != std::string::npos;
}

}  // namespace

bool Editor::Initialize(void* nativeWindow, scene::World& world, render::Renderer& renderer, rhi::IRHI& rhi,
                        const std::string& iniPath, Language language) {
  m_world = &world;
  m_renderer = &renderer;
  m_rhi = &rhi;
  m_language = language;
  m_iniBasePath = iniPath;

  IMGUI_CHECKVERSION();
  ImGui::CreateContext();
  ImGuiIO& io = ImGui::GetIO();
  io.ConfigFlags |= ImGuiConfigFlags_DockingEnable;
  io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
  ImGui::StyleColorsDark();
  ImGuiStyle& style = ImGui::GetStyle();
  style.WindowRounding = 4.0f;
  style.FrameRounding = 3.0f;
  style.GrabRounding = 3.0f;
  style.WindowPadding = ImVec2(8.0f, 8.0f);

  // 语言支持：英文沿用 ImGui 内置字体（保持既有截图一致），中文额外加载一份 CJK 字体，
  // 切换语言只改 io.FontDefault，不重建字形纹理。
  m_fontDefault = io.Fonts->AddFontDefault();
  const char* cjkCandidates[] = {
      "assets/fonts/NotoSansSC-Regular.ttf",
      "assets/fonts/SourceHanSansSC-Regular.otf",
      "C:/Windows/Fonts/msyh.ttc",   // 微软雅黑
      "C:/Windows/Fonts/simhei.ttf",  // 黑体
      "C:/Windows/Fonts/simsun.ttc",  // 宋体
  };
  for (const char* path : cjkCandidates) {
    if (!std::filesystem::exists(path)) continue;
    ImFontConfig config;
    config.FontNo = 0;  // .ttc 取第一个字面
    config.OversampleH = 2;
    config.OversampleV = 1;
    config.PixelSnapH = true;
    m_fontCjk = io.Fonts->AddFontFromFileTTF(path, 16.0f, &config,
                                             io.Fonts->GetGlyphRangesChineseSimplifiedCommon());
    if (m_fontCjk != nullptr) {
      m_cjkFontPath = path;
      break;
    }
  }
  io.Fonts->Build();
  if (m_fontCjk == nullptr) {
    // 没有 CJK 字体时中文无法显示，直接回退英文（避免出现方块/空白）。
    if (m_language == Language::Chinese) m_language = Language::English;
    std::fprintf(stderr, "stratum/editor: 未找到 CJK 字体，中文界面不可用（回退英文）\n");
  }

  // ini 在语言确定后解析一次：不同语言的窗口标题不同，各用一份布局文件。
  m_iniPath = IniPathForLanguage(m_iniBasePath, m_language);
  m_iniActive = m_iniPath;
  io.IniFilename = m_iniActive.c_str();
  const std::filesystem::path iniParent = std::filesystem::path(m_iniPath).parent_path();
  if (!iniParent.empty()) std::filesystem::create_directories(iniParent);
  m_needDefaultLayout = !std::filesystem::exists(m_iniPath) || !LayoutUsesStableIds(m_iniPath);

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
  ApplyLanguage();
  // P2 编辑器增强：记录加载时的相机状态，供 Inspector 的 Reset Camera 使用。
  SyncCameraFields();
  m_homeEye = m_editEye;
  m_homeYaw = m_editYaw;
  m_homePitch = m_editPitch;
  m_homeFovY = m_editFovY;
  m_homeNear = m_editNear;
  m_homeFar = m_editFar;
  Log(T("Editor initialized (docking, 5 panels)", "编辑器已初始化（停靠布局，5 个面板）"));
  return true;
}

void Editor::ApplyLanguage() {
  if (!m_initialized) return;
  ImGuiIO& io = ImGui::GetIO();
  const bool chinese = m_language == Language::Chinese && m_fontCjk != nullptr;
  io.FontDefault = chinese ? m_fontCjk : m_fontDefault;
}

void Editor::SetLanguage(Language language) {
  if (language == Language::Chinese && m_fontCjk == nullptr) {
    Log("Chinese UI unavailable: no CJK font found (fallback to English)");
    std::fprintf(stderr, "stratum/editor: 中文界面不可用：未找到 CJK 字体\n");
    return;
  }
  if (language == m_language) return;
  m_language = language;
  ApplyLanguage();
  if (m_initialized) {
    m_iniPath = IniPathForLanguage(m_iniBasePath, m_language);
    m_iniActive = m_iniPath;
    ImGui::GetIO().IniFilename = m_iniActive.c_str();
    m_needDefaultLayout = !std::filesystem::exists(m_iniPath) || !LayoutUsesStableIds(m_iniPath);
    if (m_needDefaultLayout) {
      // 该语言首次使用：按当前语言重建成默认停靠布局。
      m_layoutBuilt = false;
    }
    ImGui::SaveIniSettingsToDisk(m_iniPath.c_str());
  }
  Log(T("Language switched to English", "界面语言已切换为中文"));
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
  ImGui::DockBuilderDockWindow(T("Hierarchy###Hierarchy", "层级###Hierarchy"), left);
  ImGui::DockBuilderDockWindow(T("Inspector###Inspector", "检查器###Inspector"), rightTop);
  ImGui::DockBuilderDockWindow(T("Scene View###Scene View", "场景视图###Scene View"), right);
  ImGui::DockBuilderDockWindow(T("Game View###Game View", "游戏视图###Game View"), right);
  ImGui::DockBuilderDockWindow(T("Console + Stats###Console + Stats", "控制台 + 统计###Console + Stats"),
                              bottom);
  ImGui::DockBuilderFinish(dockId);
}

void Editor::Draw(const rhi::Stats& lastStats, double sortMicros, float fps) {
  if (!m_initialized) return;
  m_stats = lastStats;
  m_sortMicros = sortMicros;
  m_fps = fps;

  DrawMenuBar();
  HandleShortcuts();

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
  DrawStatusBar();

  if (m_showAbout) {
    ImGui::Begin(T("About###About", "关于###About"), &m_showAbout, ImGuiWindowFlags_AlwaysAutoResize);
    ImGui::Text("stratum-engine  P2");
    ImGui::TextDisabled("%s", T("GL / Vulkan renderer + ImGui editor", "GL / Vulkan 双后端渲染 + ImGui 编辑器"));
    ImGui::Separator();
    ImGui::Text("Ctrl+Z / Ctrl+Y   %s", T("Undo / Redo", "撤销 / 重做"));
    ImGui::Text("Ctrl+C / V / D    %s", T("Copy / Paste / Duplicate", "复制 / 粘贴 / 克隆"));
    ImGui::Text("Ctrl+S / Ctrl+O   %s", T("Save / Load scene", "保存 / 加载场景"));
    ImGui::Text("Delete            %s", T("Delete selection", "删除选中"));
    ImGui::Text("Ctrl+Click        %s", T("Multi-select", "多选"));
    ImGui::End();
  }
}

// ==================== 编辑器增强：命令栈 / 多选 / 剪贴板 ====================

void Editor::PushCommand(const std::string& label, std::function<void()> undo,
                         std::function<void()> redo) {
  m_undoStack.push_back(EditCommand{label, std::move(undo), std::move(redo)});
  if (m_undoStack.size() > 64) m_undoStack.erase(m_undoStack.begin());
  m_redoStack.clear();
}

void Editor::Undo() {
  if (m_undoStack.empty()) return;
  EditCommand command = std::move(m_undoStack.back());
  m_undoStack.pop_back();
  if (command.undo) command.undo();
  Log(std::string(T("Undo: ", "撤销: ")) + command.label);
  m_redoStack.push_back(std::move(command));
  m_editEntity = entt::null;
  SyncEditFields();
  SyncCameraFields();
}

void Editor::Redo() {
  if (m_redoStack.empty()) return;
  EditCommand command = std::move(m_redoStack.back());
  m_redoStack.pop_back();
  if (command.redo) command.redo();
  Log(std::string(T("Redo: ", "重做: ")) + command.label);
  m_undoStack.push_back(std::move(command));
  m_editEntity = entt::null;
  SyncEditFields();
  SyncCameraFields();
}

void Editor::TrackValueEdit(ValueTarget target) {
  if (ImGui::IsItemActivated()) {
    m_valueTarget = target;
    CaptureValueSnapshot(target);
  }
  if (ImGui::IsItemDeactivatedAfterEdit() && m_valueTarget == target) {
    CommitValueEdit(target);
    m_valueTarget = ValueTarget::None;
  }
}

void Editor::CaptureValueSnapshot(ValueTarget target) {
  switch (target) {
    case ValueTarget::Transform: m_world->GetTransform(m_selected, &m_snapTransform); break;
    case ValueTarget::Sprite: m_world->GetSprite(m_selected, &m_snapSprite); break;
    case ValueTarget::Camera: m_snapCamera = CurrentCameraSnapshot(); break;
    case ValueTarget::Lighting: m_snapLighting = m_world->Lights(); break;
    default: break;
  }
}

void Editor::CommitValueEdit(ValueTarget target) {
  const entt::entity entity = m_selected;
  switch (target) {
    case ValueTarget::Transform: {
      scene::Transform now;
      if (entity == entt::null || !m_world->GetTransform(entity, &now)) break;
      const scene::Transform old = m_snapTransform;
      if (old.position == now.position && old.scale == now.scale && old.rotationYDeg == now.rotationYDeg) break;
      PushCommand(T("Edit Transform", "编辑变换"), [this, entity, old] { m_world->SetTransform(entity, old); },
                  [this, entity, now] { m_world->SetTransform(entity, now); });
      break;
    }
    case ValueTarget::Sprite: {
      scene::SpriteRenderer now;
      if (entity == entt::null || !m_world->GetSprite(entity, &now)) break;
      const scene::SpriteRenderer old = m_snapSprite;
      PushCommand(T("Edit Sprite", "编辑精灵"), [this, entity, old] { m_world->SetSprite(entity, old); },
                  [this, entity, now] { m_world->SetSprite(entity, now); });
      break;
    }
    case ValueTarget::Camera: {
      const CameraSnapshot now = CurrentCameraSnapshot();
      const CameraSnapshot old = m_snapCamera;
      PushCommand(T("Edit Camera", "编辑相机"), [this, old] { ApplyCameraSnapshot(old); },
                  [this, now] { ApplyCameraSnapshot(now); });
      break;
    }
    case ValueTarget::Lighting: {
      const render::Lighting now = m_world->Lights();
      const render::Lighting old = m_snapLighting;
      PushCommand(T("Edit Lighting", "编辑光照"), [this, old] { m_world->MutableLights() = old; },
                  [this, now] { m_world->MutableLights() = now; });
      break;
    }
    default: break;
  }
}

Editor::CameraSnapshot Editor::CurrentCameraSnapshot() const {
  CameraSnapshot snapshot;
  snapshot.eye = m_editEye;
  snapshot.yaw = m_editYaw;
  snapshot.pitch = m_editPitch;
  snapshot.fovY = m_editFovY;
  snapshot.nearZ = m_editNear;
  snapshot.farZ = m_editFar;
  return snapshot;
}

void Editor::ApplyCameraSnapshot(const CameraSnapshot& snapshot) {
  m_editEye = snapshot.eye;
  m_editYaw = snapshot.yaw;
  m_editPitch = snapshot.pitch;
  m_editFovY = snapshot.fovY;
  m_editNear = snapshot.nearZ;
  m_editFar = snapshot.farZ;
  ApplyCameraFields();
}

void Editor::SelectEntity(entt::entity entity, bool additive) {
  if (!additive) {
    m_selection.clear();
    m_selection.push_back(entity);
  } else {
    const auto it = std::find(m_selection.begin(), m_selection.end(), entity);
    if (it != m_selection.end()) {
      m_selection.erase(it);
    } else {
      m_selection.push_back(entity);
    }
  }
  m_selected = m_selection.empty() ? entt::null : m_selection.back();
  SyncEditFields();
}

bool Editor::IsSelected(entt::entity entity) const {
  return std::find(m_selection.begin(), m_selection.end(), entity) != m_selection.end();
}

Editor::EntitySnapshot Editor::CaptureEntity(entt::entity entity) const {
  EntitySnapshot snapshot;
  snapshot.name = m_world->EntityName(entity);
  scene::Transform transform;
  if (!m_world->GetTransform(entity, &transform)) return snapshot;
  scene::SpriteRenderer sprite;
  if (m_world->GetSprite(entity, &sprite)) {
    snapshot.isMesh = false;
    snapshot.sprite.name = snapshot.name;
    snapshot.sprite.position = transform.position;
    snapshot.sprite.size = sprite.size;
    snapshot.sprite.rotationDeg = sprite.rotationDeg;
    snapshot.sprite.tint = sprite.tint;
    snapshot.sprite.uvMin = sprite.uvMin;
    snapshot.sprite.uvMax = sprite.uvMax;
    snapshot.sprite.layer = sprite.layer;
  } else {
    snapshot.isMesh = true;
    m_world->GetMesh(entity, &snapshot.mesh);
  }
  return snapshot;
}

entt::entity Editor::RespawnEntity(const EntitySnapshot& snapshot) {
  if (snapshot.isMesh) return m_world->SpawnMesh(snapshot.mesh, snapshot.name, *m_renderer);
  return m_world->SpawnSprite(snapshot.sprite);
}

void Editor::SaveScene() {
  std::string error;
  if (m_world->Save(kEditorScenePath, &error)) {
    Log(std::string(T("Scene saved: ", "场景已保存: ")) + kEditorScenePath);
  } else {
    Log(std::string(T("Save failed: ", "保存失败: ")) + error);
  }
}

void Editor::LoadScene() {
  if (!std::filesystem::exists(kEditorScenePath)) {
    Log(T("No saved scene yet", "尚无保存的场景"));
    return;
  }
  if (m_world->Load(kEditorScenePath, *m_rhi, *m_renderer)) {
    m_selected = entt::null;
    m_selection.clear();
    m_editEntity = entt::null;
    m_undoStack.clear();
    m_redoStack.clear();
    SyncCameraFields();
    Log(std::string(T("Scene loaded: ", "场景已加载: ")) + kEditorScenePath);
  } else {
    Log(T("Load failed", "加载失败"));
  }
}

void Editor::CopySelection() {
  m_clipboard.clear();
  for (const entt::entity entity : m_selection) m_clipboard.push_back(CaptureEntity(entity));
  if (!m_clipboard.empty()) {
    Log(T("Copied selection", "已复制选中实体"));
  }
}

void Editor::PasteClipboard() {
  if (m_clipboard.empty()) return;
  std::vector<EntitySnapshot> entries = m_clipboard;
  // 粘贴位置略偏移，避免与原实体完全重叠。
  for (EntitySnapshot& entry : entries) {
    if (entry.isMesh) {
      entry.mesh.position.x += 0.5f;
    } else {
      entry.sprite.position.x += 0.5f;
    }
  }
  const auto spawnAll = [this, entries]() {
    m_selection.clear();
    for (const EntitySnapshot& entry : entries) {
      const entt::entity entity = RespawnEntity(entry);
      if (entity != entt::null) m_selection.push_back(entity);
    }
    m_selected = m_selection.empty() ? entt::null : m_selection.back();
    SyncEditFields();
  };
  const auto destroyAll = [this]() {
    for (const entt::entity entity : m_selection) m_world->DestroyEntity(entity);
    m_selection.clear();
    m_selected = entt::null;
    m_editEntity = entt::null;
  };
  spawnAll();
  PushCommand(T("Paste", "粘贴"), destroyAll, spawnAll);
}

void Editor::DuplicateSelection() {
  if (m_selection.empty()) return;
  std::vector<EntitySnapshot> sources;
  for (const entt::entity entity : m_selection) sources.push_back(CaptureEntity(entity));
  const auto spawnAll = [this, sources]() {
    m_selection.clear();
    for (const EntitySnapshot& source : sources) {
      const entt::entity entity = RespawnEntity(source);
      if (entity != entt::null) m_selection.push_back(entity);
    }
    m_selected = m_selection.empty() ? entt::null : m_selection.back();
    SyncEditFields();
  };
  const auto destroyAll = [this]() {
    for (const entt::entity entity : m_selection) m_world->DestroyEntity(entity);
    m_selection.clear();
    m_selected = entt::null;
    m_editEntity = entt::null;
  };
  spawnAll();
  PushCommand(T("Duplicate", "克隆"), destroyAll, spawnAll);
}

void Editor::DeleteSelection() {
  if (m_selection.empty()) return;
  std::vector<EntitySnapshot> snapshots;
  for (const entt::entity entity : m_selection) snapshots.push_back(CaptureEntity(entity));
  const auto respawnAll = [this, snapshots]() {
    m_selection.clear();
    for (const EntitySnapshot& snapshot : snapshots) {
      const entt::entity entity = RespawnEntity(snapshot);
      if (entity != entt::null) m_selection.push_back(entity);
    }
    m_selected = m_selection.empty() ? entt::null : m_selection.back();
    SyncEditFields();
  };
  const auto destroyAll = [this]() {
    for (const entt::entity entity : m_selection) m_world->DestroyEntity(entity);
    m_selection.clear();
    m_selected = entt::null;
    m_editEntity = entt::null;
  };
  destroyAll();
  PushCommand(T("Delete", "删除"), respawnAll, destroyAll);
}

void Editor::HandleShortcuts() {
  const ImGuiIO& io = ImGui::GetIO();
  if (io.WantTextInput) return;
  if (io.KeyCtrl && ImGui::IsKeyPressed(ImGuiKey_Z, false)) Undo();
  if (io.KeyCtrl && ImGui::IsKeyPressed(ImGuiKey_Y, false)) Redo();
  if (io.KeyCtrl && ImGui::IsKeyPressed(ImGuiKey_S, false)) SaveScene();
  if (io.KeyCtrl && ImGui::IsKeyPressed(ImGuiKey_O, false)) LoadScene();
  if (io.KeyCtrl && ImGui::IsKeyPressed(ImGuiKey_C, false)) CopySelection();
  if (io.KeyCtrl && ImGui::IsKeyPressed(ImGuiKey_V, false)) PasteClipboard();
  if (io.KeyCtrl && ImGui::IsKeyPressed(ImGuiKey_D, false)) DuplicateSelection();
  if (ImGui::IsKeyPressed(ImGuiKey_Delete, false)) DeleteSelection();
}

void Editor::DrawMenuBar() {
  if (!ImGui::BeginMainMenuBar()) return;
  if (ImGui::BeginMenu(T("File", "文件"))) {
    if (ImGui::MenuItem(T("Save Scene", "保存场景"), "Ctrl+S")) SaveScene();
    if (ImGui::MenuItem(T("Load Scene", "加载场景"), "Ctrl+O")) LoadScene();
    ImGui::Separator();
    if (ImGui::MenuItem(T("Exit", "退出"), "Esc")) m_requestExit = true;
    ImGui::EndMenu();
  }
  if (ImGui::BeginMenu(T("Edit", "编辑"))) {
    if (ImGui::MenuItem(T("Undo", "撤销"), "Ctrl+Z", false, CanUndo())) Undo();
    if (ImGui::MenuItem(T("Redo", "重做"), "Ctrl+Y", false, CanRedo())) Redo();
    ImGui::Separator();
    if (ImGui::MenuItem(T("Copy", "复制"), "Ctrl+C", false, !m_selection.empty())) CopySelection();
    if (ImGui::MenuItem(T("Paste", "粘贴"), "Ctrl+V", false, !m_clipboard.empty())) PasteClipboard();
    if (ImGui::MenuItem(T("Duplicate", "克隆"), "Ctrl+D", false, !m_selection.empty())) DuplicateSelection();
    if (ImGui::MenuItem(T("Delete", "删除"), "Del", false, !m_selection.empty())) DeleteSelection();
    ImGui::EndMenu();
  }
  if (ImGui::BeginMenu(T("View", "视图"))) {
    ImGui::MenuItem(T("Hierarchy", "层级"), nullptr, &m_showHierarchy);
    ImGui::MenuItem(T("Inspector", "检查器"), nullptr, &m_showInspector);
    ImGui::MenuItem(T("Scene View", "场景视图"), nullptr, &m_showSceneView);
    ImGui::MenuItem(T("Game View", "游戏视图"), nullptr, &m_showGameView);
    ImGui::MenuItem(T("Console + Stats", "控制台 + 统计"), nullptr, &m_showConsole);
    ImGui::Separator();
    if (ImGui::MenuItem(T("Reset Layout", "重置布局"))) {
      m_needDefaultLayout = true;
      m_layoutBuilt = false;
    }
    ImGui::EndMenu();
  }
  if (ImGui::BeginMenu(T("Help", "帮助"))) {
    if (ImGui::MenuItem(T("About", "关于"))) m_showAbout = true;
    ImGui::EndMenu();
  }
  ImGui::EndMainMenuBar();
}

void Editor::DrawStatusBar() {
  const ImGuiWindowFlags flags =
      ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_MenuBar;
  if (!ImGui::BeginViewportSideBar("##MainStatusBar", ImGui::GetMainViewport(), ImGuiDir_Down,
                                   ImGui::GetFrameHeight(), flags)) {
    return;
  }
  if (ImGui::BeginMenuBar()) {
    ImGui::Text(T("Entities: %zu", "实体: %zu"), m_world->EntityCount());
    ImGui::Separator();
    ImGui::Text(T("Selected: %zu", "选中: %zu"), m_selection.size());
    ImGui::Separator();
    ImGui::Text("draws=%u  fps=%.1f", m_stats.draws, static_cast<double>(m_fps));
    if (CanUndo()) {
      ImGui::Separator();
      ImGui::TextDisabled("%s", m_undoStack.back().label.c_str());
    }
    ImGui::EndMenuBar();
  }
  ImGui::End();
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
  if (!ImGui::Begin(T("Hierarchy###Hierarchy", "层级###Hierarchy"), &m_showHierarchy)) {
    ImGui::End();
    return;
  }
  // 语言切换（会话内即时生效；--lang=zh|en 可指定启动语言）。
  ImGui::SetNextItemWidth(150.0f);
  int language = static_cast<int>(m_language);
  // 英文模式用的是内置字体，没有中文字形，选项文案随当前字体走。
  const char* languageItems[] = {"English", T("Chinese", "中文")};
  if (ImGui::Combo(T("Language", "语言"), &language, languageItems, 2)) {
    SetLanguage(language == 1 ? Language::Chinese : Language::English);
  }
  if (ImGui::Button(T("Instantiate Prefab", "实例化预制体"))) {
    if (m_selection.empty()) {
      const entt::entity source = FirstMesh(*m_world);
      if (source != entt::null) SelectEntity(source, false);
    }
    DuplicateSelection();
  }
  ImGui::SameLine();
  if (ImGui::Button(T("Delete", "删除"))) DeleteSelection();
  ImGui::SameLine();
  ImGui::TextDisabled(T("(%zu selected)", "（已选 %zu）"), m_selection.size());
  ImGui::Separator();
  // P2 编辑器增强：按名字/类型做大小写不敏感的过滤。
  ImGui::SetNextItemWidth(-1.0f);
  ImGui::InputTextWithHint("##entity_filter", T("filter name / type", "按名称/类型过滤"),
                           m_hierarchyFilter, sizeof(m_hierarchyFilter));
  std::size_t visible = 0;
  ImGui::BeginChild("##entity_list", ImVec2(0.0f, 0.0f), false);
  for (const entt::entity entity : m_world->Entities()) {
    const std::string name = m_world->EntityName(entity);
    const std::string type = m_world->EntityType(entity);
    if (!MatchesFilter(name + " " + type, m_hierarchyFilter)) continue;
    ++visible;
    const std::string label = name + "  [" + type + "]" +
                              "##" + std::to_string(static_cast<std::uint32_t>(entity));
    if (ImGui::Selectable(label.c_str(), IsSelected(entity))) {
      // Ctrl+点击多选/取消，普通点击单选。
      SelectEntity(entity, ImGui::GetIO().KeyCtrl);
    }
  }
  ImGui::EndChild();
  ImGui::TextDisabled(T("Entities: %zu  shown: %zu", "实体: %zu  显示: %zu"), m_world->Entities().size(),
                      visible);
  ImGui::End();
}

void Editor::DrawInspector() {
  if (!ImGui::Begin(T("Inspector###Inspector", "检查器###Inspector"), &m_showInspector)) {
    ImGui::End();
    return;
  }
  if (m_selected == entt::null) {
    ImGui::TextDisabled(T("Select an entity in Hierarchy", "在层级面板中选择一个实体"));
  } else {
    if (m_editEntity != m_selected) SyncEditFields();
    ImGui::Text("%s  [%s]", m_world->EntityName(m_selected).c_str(),
                m_world->EntityType(m_selected).c_str());
    if (m_selection.size() > 1) {
      ImGui::TextDisabled(T("%zu entities selected (editing primary)",
                            "已选 %zu 个实体（正在编辑主选中项）"),
                          m_selection.size());
    }

    if (ImGui::CollapsingHeader(T("Transform", "变换"), ImGuiTreeNodeFlags_DefaultOpen)) {
      bool changed = false;
      changed |= ImGui::DragFloat3(T("Position##transform", "位置##transform"), &m_editPosition.x, 0.05f,
                                   -100.0f, 100.0f, "%.2f");
      TrackValueEdit(ValueTarget::Transform);
      changed |= ImGui::DragFloat(T("Rotation Y", "绕 Y 旋转"), &m_editRotation, 0.5f, -360.0f, 360.0f,
                                  "%.1f");
      TrackValueEdit(ValueTarget::Transform);
      changed |= ImGui::DragFloat3(T("Scale", "缩放"), &m_editScale.x, 0.02f, 0.01f, 20.0f, "%.2f");
      TrackValueEdit(ValueTarget::Transform);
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
        ImGui::Text(T("World translation: %.3f, %.3f, %.3f", "世界坐标: %.3f, %.3f, %.3f"),
                    static_cast<double>(matrix[3][0]), static_cast<double>(matrix[3][1]),
                    static_cast<double>(matrix[3][2]));
      }
    }

    // P2 编辑器增强：世界空间 2D 的可见属性（旋转走 SpriteRenderer，而不是 Transform 的 Y 旋转）。
    scene::SpriteRenderer sprite;
    if (m_world->GetSprite(m_selected, &sprite) &&
        ImGui::CollapsingHeader(T("Sprite", "精灵"), ImGuiTreeNodeFlags_DefaultOpen)) {
      bool changed = false;
      changed |= ImGui::DragFloat2(T("Size##sprite", "尺寸##sprite"), &sprite.size.x, 0.02f, 0.01f, 50.0f,
                                   "%.2f");
      TrackValueEdit(ValueTarget::Sprite);
      changed |= ImGui::DragFloat(T("Rotation##sprite", "旋转##sprite"), &sprite.rotationDeg, 0.5f, -360.0f,
                                  360.0f, "%.1f");
      TrackValueEdit(ValueTarget::Sprite);
      changed |= ImGui::ColorEdit4(T("Tint", "着色"), &sprite.tint.x);
      TrackValueEdit(ValueTarget::Sprite);
      changed |= ImGui::DragFloat2(T("UV Min", "UV 最小值"), &sprite.uvMin.x, 0.005f, 0.0f, 1.0f, "%.3f");
      TrackValueEdit(ValueTarget::Sprite);
      changed |= ImGui::DragFloat2(T("UV Max", "UV 最大值"), &sprite.uvMax.x, 0.005f, 0.0f, 1.0f, "%.3f");
      TrackValueEdit(ValueTarget::Sprite);
      int layer = static_cast<int>(sprite.layer);
      if (ImGui::DragInt(T("Layer", "层"), &layer, 1, 0, 255)) {
        sprite.layer = static_cast<std::uint8_t>(layer);
        changed = true;
      }
      TrackValueEdit(ValueTarget::Sprite);
      if (changed) m_world->SetSprite(m_selected, sprite);
    }
  }

  DrawCameraSection();
  DrawLightingSection();
  DrawPostFxSection();

  ImGui::Separator();
  if (ImGui::Button(T("Save Scene", "保存场景"))) SaveScene();
  ImGui::SameLine();
  if (ImGui::Button(T("Load Scene", "加载场景"))) LoadScene();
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
  if (!ImGui::CollapsingHeader(T("Camera", "相机"), ImGuiTreeNodeFlags_DefaultOpen)) return;
  SyncCameraFields();
  bool changed = false;
  changed |= ImGui::DragFloat3(T("Eye", "眼位"), &m_editEye.x, 0.05f, -200.0f, 200.0f, "%.2f");
  TrackValueEdit(ValueTarget::Camera);
  changed |= ImGui::DragFloat(T("Yaw", "偏航"), &m_editYaw, 0.5f, -360.0f, 360.0f, "%.1f");
  TrackValueEdit(ValueTarget::Camera);
  changed |= ImGui::DragFloat(T("Pitch", "俯仰"), &m_editPitch, 0.5f, -89.0f, 89.0f, "%.1f");
  TrackValueEdit(ValueTarget::Camera);
  changed |= ImGui::DragFloat(T("FOV Y", "垂直视角"), &m_editFovY, 0.2f, 10.0f, 120.0f, "%.1f");
  TrackValueEdit(ValueTarget::Camera);
  changed |= ImGui::DragFloat(T("Near", "近裁剪面"), &m_editNear, 0.005f, 0.01f, 10.0f, "%.3f");
  TrackValueEdit(ValueTarget::Camera);
  changed |= ImGui::DragFloat(T("Far", "远裁剪面"), &m_editFar, 1.0f, 1.0f, 5000.0f, "%.1f");
  TrackValueEdit(ValueTarget::Camera);
  if (changed) {
    if (m_editFar <= m_editNear + 0.01f) m_editFar = m_editNear + 0.01f;
    ApplyCameraFields();
  }
  if (ImGui::Button(T("Reset Camera", "重置相机"))) {
    m_editEye = m_homeEye;
    m_editYaw = m_homeYaw;
    m_editPitch = m_homePitch;
    m_editFovY = m_homeFovY;
    m_editNear = m_homeNear;
    m_editFar = m_homeFar;
    ApplyCameraFields();
    Log(T("Camera reset to load-time state", "相机已重置为加载时状态"));
  }
  ImGui::SameLine();
  ImGui::TextDisabled(T("aspect %.3f", "宽高比 %.3f"), static_cast<double>(AspectOf(m_world->Camera())));
}

void Editor::DrawLightingSection() {
  if (!ImGui::CollapsingHeader(T("Lighting", "光照"), ImGuiTreeNodeFlags_DefaultOpen)) return;
  render::Lighting& lighting = m_world->MutableLights();
  ImGui::DragFloat(T("Ambient", "环境光"), &lighting.ambient, 0.005f, 0.0f, 2.0f, "%.3f");
  TrackValueEdit(ValueTarget::Lighting);
  int count = static_cast<int>(lighting.count);
  if (ImGui::SliderInt(T("Lights", "灯光数量"), &count, 0, 3)) {
    lighting.count = static_cast<std::uint32_t>(count < 0 ? 0 : count);
  }
  TrackValueEdit(ValueTarget::Lighting);
  for (std::uint32_t i = 0; i < lighting.count && i < 3; ++i) {
    ImGui::PushID(static_cast<int>(i));
    ImGui::Text(T("Light %u", "灯光 %u"), i);
    ImGui::DragFloat3(T("Direction", "方向"), &lighting.lights[i].direction.x, 0.02f, -1.0f, 1.0f, "%.2f");
    TrackValueEdit(ValueTarget::Lighting);
    ImGui::ColorEdit3(T("Color", "颜色"), &lighting.lights[i].color.x);
    TrackValueEdit(ValueTarget::Lighting);
    ImGui::DragFloat(T("Intensity", "强度"), &lighting.lights[i].intensity, 0.02f, 0.0f, 8.0f, "%.2f");
    TrackValueEdit(ValueTarget::Lighting);
    ImGui::PopID();
  }
}

void Editor::DrawPostFxSection() {
  if (!ImGui::CollapsingHeader(T("Post FX", "后处理"), ImGuiTreeNodeFlags_DefaultOpen)) return;
  if (m_postProcess == nullptr) {
    ImGui::TextDisabled(T("Post FX disabled (--post=off)", "后处理已关闭（--post=off）"));
    return;
  }
  render::PostProcessParams params = m_postProcess->Params();
  bool changed = false;
  changed |= ImGui::DragFloat(T("Bloom Threshold", "泛光阈值"), &params.bloomThreshold, 0.01f, 0.0f, 4.0f,
                              "%.2f");
  changed |= ImGui::DragFloat(T("Bloom Intensity", "泛光强度"), &params.bloomIntensity, 0.01f, 0.0f, 4.0f,
                              "%.2f");
  changed |= ImGui::DragFloat(T("Exposure", "曝光"), &params.exposure, 0.01f, 0.05f, 8.0f, "%.2f");
  changed |= ImGui::Checkbox("FXAA", &params.fxaa);
  if (changed) m_postProcess->SetParams(params);
  if (ImGui::Button(T("Reset Post FX", "重置后处理"))) {
    m_postProcess->SetParams(render::PostProcessParams{});
    Log(T("Post FX reset to defaults", "后处理参数已重置"));
  }
}

void Editor::DrawSceneView() {
  if (!ImGui::Begin(T("Scene View###Scene View", "场景视图###Scene View"), &m_showSceneView,
                    ImGuiWindowFlags_NoScrollbar)) {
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
  if (!ImGui::Begin(T("Game View###Game View", "游戏视图###Game View"), &m_showGameView)) {
    ImGui::End();
    return;
  }
  const ImGuiIO& io = ImGui::GetIO();
  ImGui::Text(T("Game View", "游戏视图"));
  ImGui::TextDisabled(T("Main window renders the scene; size %.0fx%.0f",
                        "主窗口渲染场景；尺寸 %.0fx%.0f"),
                      static_cast<double>(io.DisplaySize.x), static_cast<double>(io.DisplaySize.y));
  ImGui::Separator();
  ImGui::Text("draws=%u  passes=%u  pipes=%u", m_stats.draws, m_stats.passes, m_stats.pipelineSwitches);
  ImGui::Text("verts=%llu  items=%u", static_cast<unsigned long long>(m_stats.vertices), m_stats.queueItems);
  ImGui::Text("sort=%.2f us  fps=%.1f", m_sortMicros, static_cast<double>(m_fps));
  ImGui::End();
}

void Editor::DrawConsole() {
  if (!ImGui::Begin(T("Console + Stats###Console + Stats", "控制台 + 统计###Console + Stats"), &m_showConsole)) {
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
