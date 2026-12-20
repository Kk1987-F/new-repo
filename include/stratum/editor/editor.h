#pragma once
// P1 编辑器：ImGui docking 五面板（Hierarchy / Inspector / Scene View / Game View / Console+Stats）。
// 公共头不出现 GLFW/GL 类型；后端初始化封装在 editor.cpp。
#include <cstdint>
#include <string>
#include <vector>

#include <entt/entt.hpp>
#include <glm/glm.hpp>

#include "stratum/rhi/irhi.h"
#include "stratum/rhi/types.h"

namespace stratum::render {
class Renderer;
class PostProcess;
}
namespace stratum::scene {
class World;
}

struct ImFont;

namespace stratum::editor {

// 界面语言：默认为中文（无 CJK 字体时回退英文），--lang=en 可切回英文。
enum class Language { English = 0, Chinese = 1 };

class Editor {
 public:
  bool Initialize(void* nativeWindow, scene::World& world, render::Renderer& renderer, rhi::IRHI& rhi,
                  const std::string& iniPath, Language language = Language::Chinese);
  void Shutdown();

  void BeginFrame();
  void Draw(const rhi::Stats& lastStats, double sortMicros, float fps);
  void EndFrameAndRender();

  bool WantsMouse() const;
  bool WantsKeyboard() const;
  entt::entity Selected() const { return m_selected; }
  void Log(const std::string& message);
  // P2 后处理增强：nullptr 表示 --post=off，Post FX 面板只显示提示。
  void SetPostProcess(render::PostProcess* postProcess) { m_postProcess = postProcess; }
  // 界面语言：可在运行时切换（面板内下拉框），也可由 --lang=zh|en 指定。
  void SetLanguage(Language language);
  Language CurrentLanguage() const { return m_language; }
  bool HasChineseFont() const { return m_fontCjk != nullptr; }

 private:
  void BuildDefaultLayout(unsigned int dockId);
  void DrawHierarchy();
  void DrawInspector();
  void DrawSceneView();
  void DrawGameView();
  void DrawConsole();
  void SyncEditFields();
  // P2 编辑器增强：相机（眼位/朝向/FOV/裁剪面）与光照（3 盏方向光 + 环境项）。
  void DrawCameraSection();
  void DrawLightingSection();
  void DrawPostFxSection();
  void SyncCameraFields();
  void ApplyCameraFields();
  // 文案查表：language == Chinese 时取中文，否则取英文。
  const char* T(const char* english, const char* chinese) const {
    return m_language == Language::Chinese ? chinese : english;
  }
  void ApplyLanguage();

  scene::World* m_world = nullptr;
  render::Renderer* m_renderer = nullptr;
  rhi::IRHI* m_rhi = nullptr;
  render::PostProcess* m_postProcess = nullptr;

  entt::entity m_selected = entt::null;
  entt::entity m_editEntity = entt::null;
  glm::vec3 m_editPosition{0.0f};
  glm::vec3 m_editScale{1.0f};
  float m_editRotation = 0.0f;

  // 相机编辑缓存（与 Camera3D 每帧同步；Camera3D 只有 Configure/Move/Rotate 写入接口）。
  glm::vec3 m_editEye{0.0f};
  float m_editYaw = 0.0f;
  float m_editPitch = 0.0f;
  float m_editFovY = 55.0f;
  float m_editNear = 0.1f;
  float m_editFar = 100.0f;
  // 加载时的相机快照（Reset Camera 用）。
  glm::vec3 m_homeEye{0.0f};
  float m_homeYaw = 0.0f;
  float m_homePitch = 0.0f;
  float m_homeFovY = 55.0f;
  float m_homeNear = 0.1f;
  float m_homeFar = 100.0f;

  char m_hierarchyFilter[64] = {};

  std::string m_iniPath = "build/imgui.ini";
  std::string m_iniBasePath = "build/imgui.ini";
  // io.IniFilename 指向这里：切换语言时重新赋值并刷新指针，避免悬空。
  std::string m_iniActive;
  Language m_language = Language::Chinese;
  ImFont* m_fontDefault = nullptr;
  ImFont* m_fontCjk = nullptr;
  std::string m_cjkFontPath;
  std::vector<std::string> m_log;
  rhi::Stats m_stats{};
  double m_sortMicros = 0.0;
  float m_fps = 0.0f;

  bool m_initialized = false;
  bool m_layoutBuilt = false;
  bool m_needDefaultLayout = false;
  bool m_showHierarchy = true;
  bool m_showInspector = true;
  bool m_showSceneView = true;
  bool m_showGameView = true;
  bool m_showConsole = true;
};

}  // namespace stratum::editor
