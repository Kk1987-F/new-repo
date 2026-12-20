// §8.5 主循环：参数解析 → 场景装载 → 提取/排序/绘制 → 统计。
// 上层只依赖 IRHI / RenderQueue / Renderer / World，不出现任何图形 API 类型。
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <string>
#include <vector>

#include <glm/glm.hpp>

#include "stratum/asset/font_atlas.h"
#include "stratum/asset/image_io.h"
#include "stratum/asset/texture.h"
#include "stratum/debug/debug_draw.h"
#include "stratum/editor/editor.h"
#include "stratum/platform/window.h"
#include "stratum/render/render_queue.h"
#include "stratum/render/render_stats.h"
#include "stratum/render/renderer.h"
#include "stratum/render/post_process.h"
#include "stratum/render/sprite_batch.h"
#include "stratum/rhi/irhi.h"
#include "stratum/scene/particle_system.h"
#include "stratum/scene/world.h"

namespace {

struct Options {
  std::string backend = "gl";
  std::string scene = "assets/scene01.json";
  std::string capture;
  std::uint32_t frames = 0;  // 0 = 不限制
  std::uint32_t width = 1280;
  std::uint32_t height = 720;
  bool post = false;
  bool editor = true;
  bool debug = false;
  std::uint32_t views = 1;  // P2 分屏：1 = 单视口，2 = 左右分屏
  // P2 后处理增强：链上参数（默认值与 P1 硬编码一致，参考帧不变）。
  float exposure = 1.0f;
  float bloomThreshold = 0.9f;
  float bloomIntensity = 0.6f;
  bool fxaa = true;
  // 编辑器界面语言（默认中文，--lang=en 切回英文）。
  std::string lang = "zh";
  // 粒子系统演示（默认关闭，不影响既有参考帧）。
  bool particles = false;
};

bool ParseU32(const char* text, std::uint32_t* out) {
  if (text == nullptr || *text == '\0') return false;
  char* end = nullptr;
  const unsigned long value = std::strtoul(text, &end, 10);
  if (end == text || *end != '\0') return false;
  *out = static_cast<std::uint32_t>(value);
  return true;
}
bool ParseFloat(const char* text, float* out) {
  if (text == nullptr || *text == '\0') return false;
  char* end = nullptr;
  const float value = std::strtof(text, &end);
  if (end == text || *end != '\0') return false;
  *out = value;
  return true;
}

bool ParseBackend(const std::string& name, stratum::rhi::BackendKind* kind) {

  if (name == "null") {
    *kind = stratum::rhi::BackendKind::Null;
    return true;
  }
  if (name == "gl") {
    *kind = stratum::rhi::BackendKind::OpenGL;
    return true;
  }
  if (name == "vulkan") {
    *kind = stratum::rhi::BackendKind::Vulkan;
    return true;
  }
  return false;
}

bool ParseArgs(int argc, char** argv, Options* opt) {
  for (int i = 1; i < argc; ++i) {
    const std::string arg = argv[i];
    if (arg.rfind("--backend=", 0) == 0) {
      opt->backend = arg.substr(10);
    } else if (arg.rfind("--scene=", 0) == 0) {
      opt->scene = arg.substr(8);
    } else if (arg.rfind("--frames=", 0) == 0) {
      if (!ParseU32(arg.c_str() + 9, &opt->frames)) return false;
    } else if (arg.rfind("--capture=", 0) == 0) {
      opt->capture = arg.substr(10);
    } else if (arg.rfind("--width=", 0) == 0) {
      if (!ParseU32(arg.c_str() + 8, &opt->width)) return false;
    } else if (arg.rfind("--height=", 0) == 0) {
      if (!ParseU32(arg.c_str() + 9, &opt->height)) return false;
    } else if (arg.rfind("--post=", 0) == 0) {
      const std::string value = arg.substr(7);
      if (value == "on") {
        opt->post = true;
      } else if (value == "off") {
        opt->post = false;
      } else {
        std::fprintf(stderr, "stratum: --post expects on|off\n");
        return false;
      }
    } else if (arg.rfind("--editor=", 0) == 0) {
      const std::string value = arg.substr(9);
      if (value == "on") {
        opt->editor = true;
      } else if (value == "off") {
        opt->editor = false;
      } else {
        std::fprintf(stderr, "stratum: --editor expects on|off\n");
        return false;
      }
    } else if (arg.rfind("--debug=", 0) == 0) {
      const std::string value = arg.substr(8);
      if (value == "on") {
        opt->debug = true;
      } else if (value == "off") {
        opt->debug = false;
      } else {
        std::fprintf(stderr, "stratum: --debug expects on|off\n");
        return false;
      }
    } else if (arg.rfind("--views=", 0) == 0) {
      if (!ParseU32(arg.c_str() + 8, &opt->views) || (opt->views != 1 && opt->views != 2)) {
        std::fprintf(stderr, "stratum: --views expects 1|2\n");
        return false;
      }
    } else if (arg.rfind("--lang=", 0) == 0) {
      const std::string value = arg.substr(7);
      if (value != "en" && value != "zh") {
        std::fprintf(stderr, "stratum: --lang expects en|zh\n");
        return false;
      }
      opt->lang = value;
    } else if (arg.rfind("--particles=", 0) == 0) {
      const std::string value = arg.substr(12);
      if (value == "on") {
        opt->particles = true;
      } else if (value == "off") {
        opt->particles = false;
      } else {
        std::fprintf(stderr, "stratum: --particles expects on|off\n");
        return false;
      }
    } else if (arg.rfind("--exposure=", 0) == 0) {
      if (!ParseFloat(arg.c_str() + 11, &opt->exposure) || opt->exposure <= 0.0f) {
        std::fprintf(stderr, "stratum: --exposure expects a positive float\n");
        return false;
      }
    } else if (arg.rfind("--bloom-threshold=", 0) == 0) {
      if (!ParseFloat(arg.c_str() + 18, &opt->bloomThreshold)) return false;
    } else if (arg.rfind("--bloom-intensity=", 0) == 0) {
      if (!ParseFloat(arg.c_str() + 18, &opt->bloomIntensity)) return false;
    } else if (arg.rfind("--fxaa=", 0) == 0) {
      const std::string value = arg.substr(7);
      if (value == "on") {
        opt->fxaa = true;
      } else if (value == "off") {
        opt->fxaa = false;
      } else {
        std::fprintf(stderr, "stratum: --fxaa expects on|off\n");
        return false;
      }
    } else {
      std::fprintf(stderr, "stratum: unknown argument: %s\n", arg.c_str());
      return false;
    }
  }
  return true;
}

void UpdateFreeFlyCamera(stratum::render::Camera3D& camera, stratum::platform::Window& window,
                         float dt, float moveSpeed, bool allowLook, bool allowMove) {
  const stratum::platform::MouseDelta mouse = window.ConsumeMouseDelta();
  if (allowLook && (mouse.x != 0.0f || mouse.y != 0.0f)) {
    camera.Rotate(mouse.x * 0.12f, -mouse.y * 0.12f);
  }
  if (!allowMove) return;
  glm::vec3 direction(0.0f);
  if (window.IsKeyDown(stratum::platform::Key::W)) direction += camera.Forward();
  if (window.IsKeyDown(stratum::platform::Key::S)) direction -= camera.Forward();
  if (window.IsKeyDown(stratum::platform::Key::D)) direction += camera.Right();
  if (window.IsKeyDown(stratum::platform::Key::A)) direction -= camera.Right();
  if (window.IsKeyDown(stratum::platform::Key::E)) direction += glm::vec3(0.0f, 1.0f, 0.0f);
  if (window.IsKeyDown(stratum::platform::Key::Q)) direction -= glm::vec3(0.0f, 1.0f, 0.0f);
  if (glm::length(direction) <= 0.0f) return;
  const float speed = window.IsKeyDown(stratum::platform::Key::LeftControl) ? moveSpeed * 4.0f : moveSpeed;
  camera.Move(glm::normalize(direction) * speed * dt);
}

void DrawText(stratum::render::SpriteBatch& sprites, const stratum::asset::FontAtlas& font,
              std::uint8_t layer, float x, float baselineY, float scale, const glm::vec4& color,
              const std::string& text) {
  float penX = x;
  for (const char c : text) {
    const stratum::asset::Glyph* glyph = font.GlyphFor(c);
    if (glyph == nullptr) continue;
    if (glyph->width > 0.0f && glyph->height > 0.0f) {
      sprites.AddScreenSprite(layer, font.AtlasId(),
                              {penX + glyph->xoff * scale, baselineY + glyph->yoff * scale},
                              {glyph->width * scale, glyph->height * scale}, 0.0f, color,
                              {glyph->u0, glyph->v0}, {glyph->u1, glyph->v1});
    }
    penX += glyph->advance * scale;
  }
}

void BuildUi(stratum::render::SpriteBatch& sprites, const stratum::asset::FontAtlas& font,
             const std::string& hudText, const stratum::rhi::Stats& lastStats, double sortMicros,
             const stratum::rhi::Extent2D& extent) {
  (void)extent;
  // 统计浮层（layer 0xE0）：面板 + 一行数字，与 HUD 共用字体图集。
  // 固定列宽：保证 Null/GL 两后端的顶点数逐帧完全相等（A4）。
  char statsText[160];
  const double sortForUi = sortMicros < 0.0 ? 0.0 : (sortMicros > 999.99 ? 999.99 : sortMicros);
  std::snprintf(statsText, sizeof(statsText), "draws=%2u pipes=%2u verts=%6llu items=%4u sort=%06.2fus",
                lastStats.draws, lastStats.pipelineSwitches,
                static_cast<unsigned long long>(lastStats.vertices), lastStats.queueItems, sortForUi);
  const float panelScale = 0.85f;
  const float panelWidth = 12.0f + static_cast<float>(std::strlen(statsText)) * 13.2f * panelScale + 12.0f;
  const float panelHeight = 34.0f;
  sprites.AddScreenSprite(stratum::rhi::layer::kOverlay, font.AtlasId(), {16.0f, 16.0f},
                          {panelWidth, panelHeight}, 0.0f, {0.02f, 0.03f, 0.05f, 0.62f},
                          {font.WhiteU0(), font.WhiteV0()}, {font.WhiteU1(), font.WhiteV1()});
  DrawText(sprites, font, stratum::rhi::layer::kOverlay, 28.0f, 39.0f, panelScale,
           {0.75f, 0.9f, 1.0f, 0.95f}, statsText);

  // HUD（layer 0x90）：场景文本，固定 64 字符。
  DrawText(sprites, font, stratum::rhi::layer::kHud, 24.0f, 82.0f, 1.0f,
           {0.95f, 0.96f, 0.98f, 0.95f}, hudText);
}

void AddStats(stratum::rhi::Stats* total, const stratum::rhi::Stats& frame) {
  total->draws += frame.draws;
  total->passes += frame.passes;
  total->pipelineSwitches += frame.pipelineSwitches;
  total->bufferBinds += frame.bufferBinds;
  total->vertices += frame.vertices;
  total->queueItems += frame.queueItems;
  total->indexSaturated += frame.indexSaturated;
  total->screenDepthViolation += frame.screenDepthViolation;
  total->nanDepth += frame.nanDepth;
  total->unknownLayer += frame.unknownLayer;
}

// P2：调试 AABB（mesh 绿 / sprite 黄）。只在 --debug=on 时进入队列。
void BuildDebugAabbs(const stratum::scene::World& world, stratum::debug::DebugDraw& debug) {
  for (const entt::entity entity : world.Entities()) {
    glm::vec3 min(0.0f);
    glm::vec3 max(0.0f);
    if (!world.EntityAabb(entity, &min, &max)) continue;
    const bool mesh = world.EntityType(entity) == "Mesh";
    const glm::vec4 color = mesh ? glm::vec4(0.25f, 1.0f, 0.55f, 0.85f) : glm::vec4(1.0f, 0.85f, 0.25f, 0.7f);
    debug.AddWireAabb(min, max, color);
  }
}

}  // namespace

int main(int argc, char** argv) {
  Options opt;
  if (!ParseArgs(argc, argv, &opt)) {
    std::fprintf(stderr,
                 "usage: stratum_app [--backend=gl|null|vulkan] [--scene=<path>] [--frames=<n>] "
                 "[--width=<n>] [--height=<n>] [--capture=<png>] [--post=on|off] [--editor=on|off] "
                 "[--debug=on|off] [--views=1|2] [--lang=en|zh] [--particles=on|off] [--exposure=<f>] "
                 "[--bloom-threshold=<f>] [--bloom-intensity=<f>] [--fxaa=on|off]\n");
    return 2;
  }

  stratum::rhi::BackendKind kind = stratum::rhi::BackendKind::Null;
  if (!ParseBackend(opt.backend, &kind)) {
    std::fprintf(stderr, "stratum: unknown backend '%s'\n", opt.backend.c_str());
    return 2;
  }
  // P2 分屏：后处理链目前按整屏组织，分屏先限制为 post off；编辑器保持单视口。
  if (opt.views > 1 && opt.post) {
    std::fprintf(stderr, "stratum: --views=2 需要 --post=off\n");
    return 2;
  }
  if (opt.views > 1 && opt.editor) {
    std::printf("stratum: --views=2 关闭编辑器（编辑器仅单视口）\n");
    opt.editor = false;
  }

  // GL 需要窗口与 4.6 core 上下文；Vulkan 需要 GLFW_NO_API 窗口；Null 保持无窗口（A3 的零 GPU 调用）。
  stratum::platform::Window window;
  stratum::rhi::SwapchainDesc swapchainDesc;
  swapchainDesc.size = {opt.width, opt.height};
  swapchainDesc.vsync = false;
  if (kind == stratum::rhi::BackendKind::OpenGL || kind == stratum::rhi::BackendKind::Vulkan) {
    stratum::platform::WindowDesc windowDesc;
    windowDesc.width = opt.width;
    windowDesc.height = opt.height;
    windowDesc.title = kind == stratum::rhi::BackendKind::Vulkan ? "stratum-engine P2 (Vulkan)"
                                                                 : "stratum-engine P2 (OpenGL)";
    windowDesc.vsync = false;
    windowDesc.api = kind == stratum::rhi::BackendKind::Vulkan ? stratum::platform::WindowApi::None
                                                               : stratum::platform::WindowApi::OpenGL;
    if (!window.Create(windowDesc)) return 2;
    swapchainDesc.nativeWindow = window.NativeHandle();
    swapchainDesc.size = {window.Width(), window.Height()};
  }

  std::unique_ptr<stratum::rhi::IRHI> rhi = stratum::rhi::CreateRHIBackend(kind, swapchainDesc);
  if (!rhi) {
    std::fprintf(stderr, "stratum: backend '%s' init failed\n", opt.backend.c_str());
    return 2;
  }

  stratum::render::Renderer renderer(*rhi);
  if (!renderer.Initialize()) return 2;

  stratum::render::SpriteBatch sprites(*rhi);
  if (!sprites.Initialize()) return 2;
  stratum::debug::DebugDraw debugDraw;

  const stratum::asset::Texture2D atlas = stratum::asset::CreateCheckerAtlas(*rhi, 4, 4);
  const std::uint16_t spriteAtlasId = sprites.RegisterAtlas(atlas.texture, atlas.sampler);
  if (spriteAtlasId != 0) {
    std::fprintf(stderr, "stratum: 世界精灵图集必须是 atlas 0\n");
    return 2;
  }

  stratum::asset::FontAtlas font;
  std::string fontError;
  if (!font.Bake(*rhi, "assets/fonts/RobotoMono-Regular.ttf", 22.0f, &fontError)) {
    std::fprintf(stderr, "stratum: 字体图集烘焙失败: %s\n", fontError.c_str());
    return 2;
  }
  const std::uint16_t fontAtlasId = sprites.RegisterAtlas(font.Texture(), font.Sampler());
  font.SetAtlasId(fontAtlasId);

  // 引擎系统扩展：CPU 粒子系统（固定种子，--frames 下可复现）。
  stratum::scene::ParticleSystem particles;
  const auto drawParticles = [&](stratum::render::SpriteBatch& batch) {
    if (!opt.particles) return;
    particles.Render(batch, stratum::rhi::layer::kTransparentWorld2D, font.AtlasId(),
                     {font.WhiteU0(), font.WhiteV0()}, {font.WhiteU1(), font.WhiteV1()});
  };

  // P2 分屏：右视口用独立的 SpriteBatch，避免两个视口在同一帧覆盖动态顶点缓冲。
  std::unique_ptr<stratum::render::SpriteBatch> spritesB;
  if (opt.views == 2) {
    spritesB = std::make_unique<stratum::render::SpriteBatch>(*rhi);
    if (!spritesB->Initialize()) return 2;
    if (spritesB->RegisterAtlas(atlas.texture, atlas.sampler) != 0) {
      std::fprintf(stderr, "stratum: 分屏图集注册失败（世界图集必须是 atlas 0）\n");
      return 2;
    }
    spritesB->RegisterAtlas(font.Texture(), font.Sampler());
  }

  stratum::scene::World world;
  if (!world.Load(opt.scene, *rhi, renderer)) return 2;

  stratum::render::Camera3D& camera = world.Camera();
  std::unique_ptr<stratum::render::Camera3D> secondaryCamera;
  if (opt.views == 2) secondaryCamera = std::make_unique<stratum::render::Camera3D>();

  // views==2 时每个视口只有半窗宽，aspect 必须按半宽计算，否则左右画面会被横向拉伸。
  float viewAspect = 1.0f;
  const auto updateAspects = [&](const stratum::rhi::Extent2D& size) {
    const float heightPx = static_cast<float>(size.height == 0 ? 1 : size.height);
    const float full = static_cast<float>(size.width) / heightPx;
    viewAspect = opt.views == 2 ? full * 0.5f : full;
    camera.SetAspect(viewAspect);
    if (secondaryCamera) secondaryCamera->SetAspect(viewAspect);
  };
  updateAspects(swapchainDesc.size);

  // 副相机的位姿每帧由主相机推导：右后方偏移 + 看向主视线前方，得到侧视角。
  const auto updateSecondaryCamera = [&]() {
    if (!secondaryCamera) return;
    const glm::vec3 eye =
        camera.Eye() + camera.Right() * 6.0f + glm::vec3(0.0f, 2.0f, 0.0f) - camera.Forward() * 2.0f;
    const glm::vec3 target = camera.Eye() + camera.Forward() * 12.0f;
    secondaryCamera->Configure(eye, target, 55.0f, viewAspect, camera.Near(), camera.Far());
  };

  // 分屏右视口：不清色（保留左视口），只清深度。
  std::unique_ptr<stratum::render::RenderQueue> queueB;
  if (secondaryCamera) queueB = std::make_unique<stratum::render::RenderQueue>();

  std::unique_ptr<stratum::render::PostProcess> postProcess;
  if (opt.post) {
    postProcess = std::make_unique<stratum::render::PostProcess>(*rhi);
    if (!postProcess->Initialize(swapchainDesc.size)) {
      std::fprintf(stderr, "stratum: 后处理初始化失败\n");
      return 2;
    }
    stratum::render::PostProcessParams params;
    params.exposure = opt.exposure;
    params.bloomThreshold = opt.bloomThreshold;
    params.bloomIntensity = opt.bloomIntensity;
    params.fxaa = opt.fxaa;
    postProcess->SetParams(params);
  }

  std::unique_ptr<stratum::editor::Editor> editorUi;
  if (kind == stratum::rhi::BackendKind::OpenGL && opt.editor) {
    editorUi = std::make_unique<stratum::editor::Editor>();
    const stratum::editor::Language language = opt.lang == "zh" ? stratum::editor::Language::Chinese
                                                               : stratum::editor::Language::English;
    if (!editorUi->Initialize(window.NativeHandle(), world, renderer, *rhi, "build/imgui.ini", language)) {
      std::fprintf(stderr, "stratum: 编辑器初始化失败\n");
      return 2;
    }
    window.SetCursorCaptured(false);
    editorUi->SetPostProcess(postProcess.get());
    if (opt.lang == "zh" && !editorUi->HasChineseFont()) {
      std::fprintf(stderr, "stratum: 中文界面不可用（未找到 CJK 字体），已回退英文\n");
    }
  }

  stratum::rhi::RenderPassDesc pass;
  pass.colorTarget = opt.post ? postProcess->SceneColor() : rhi->GetBackBuffer();
  pass.clearColor = true;
  pass.depthEnabled = true;
  pass.clearDepth = true;

  stratum::rhi::RenderPassDesc uiPass;
  uiPass.colorTarget = rhi->GetBackBuffer();
  uiPass.clearColor = false;
  uiPass.depthEnabled = false;
  uiPass.clearDepth = false;

  // 分屏右视口 pass：不清色（保留左视口），只清深度。
  stratum::rhi::RenderPassDesc splitPassB = pass;
  splitPassB.clearColor = false;
  splitPassB.clearDepth = true;

  stratum::render::RenderQueue queue;
  stratum::render::RenderQueue uiQueue;
  stratum::rhi::Stats totalStats;
  stratum::rhi::Stats lastFrameStats;
  stratum::render::StatsPrinter printer;
  double lastSortMicros = 0.0;
  std::uint32_t frame = 0;
  bool captured = false;
  constexpr float kFixedDt = 1.0f / 60.0f;
  float accumulator = 0.0f;

  while (opt.frames == 0 || frame < opt.frames) {
    if (editorUi && editorUi->WantsExit()) break;
    float dt = kFixedDt;
    if (window.Valid()) {
      if (!window.Poll()) break;
      // --frames=N 是参考帧运行：固定步长，保证 GL/VK 动画相位一致（C2/C3 可复现）。
      dt = opt.frames == 0 ? window.Tick() : kFixedDt;
      if (dt > 0.1f) dt = 0.1f;
      if (window.IsKeyDown(stratum::platform::Key::Escape)) break;
      if (window.ConsumeResized()) {
        swapchainDesc.size = {window.Width(), window.Height()};
        rhi->ResizeSwapchain(swapchainDesc.size);
        if (postProcess) {
          postProcess->Resize(swapchainDesc.size);
          pass.colorTarget = postProcess->SceneColor();
        }
        updateAspects(swapchainDesc.size);
      }
      if (editorUi) {
        editorUi->BeginFrame();
        editorUi->Draw(lastFrameStats, lastSortMicros, dt > 0.0f ? 1.0f / dt : 0.0f);
        const bool rightDown = window.IsMouseButtonDown(stratum::platform::MouseButton::Right);
        window.SetCursorCaptured(rightDown);
        UpdateFreeFlyCamera(camera, window, dt, world.MoveSpeed(), rightDown, !editorUi->WantsKeyboard());
      } else if (opt.frames == 0) {
        // 交互模式才接收自由飞行输入；--frames=N 的参考帧运行保持相机静止，
        // 避免鼠标/窗口焦点导致截图不可复现（C3）。
        UpdateFreeFlyCamera(camera, window, dt, world.MoveSpeed(), true, true);
      }
    }

    // §5.1：固定步长累加器 + 渲染插值（P2 才把物理挂到 FixedUpdate）。
    accumulator += dt;
    int steps = 0;
    while (accumulator >= kFixedDt && steps < 8) {
      world.FixedUpdate(kFixedDt);
      accumulator -= kFixedDt;
      ++steps;
    }
    world.SetInterpolationAlpha(accumulator / kFixedDt);
    if (opt.particles) particles.Update(dt);

    updateSecondaryCamera();

    const stratum::rhi::Handle cmd = rhi->BeginFrame();
    stratum::rhi::Stats frameStats;
    double sortMicros = 0.0;
    const auto width = static_cast<float>(window.Valid() ? window.Width() : swapchainDesc.size.width);
    const auto height = static_cast<float>(window.Valid() ? window.Height() : swapchainDesc.size.height);
    if (!postProcess && opt.views == 2 && spritesB && secondaryCamera && queueB) {
      // P2 分屏：左视口主相机（清色）→ 右视口副相机（保色只清深度）→ 全屏 UI。
      const float halfWidth = width * 0.5f;
      queue.BeginFrame(pass);
      sprites.BeginFrame();
      world.Extract(camera, queue, renderer, sprites);
      drawParticles(sprites);
      if (opt.debug) {
        debugDraw.BeginFrame();
        BuildDebugAabbs(world, debugDraw);
        debugDraw.FlushWorld(sprites, camera, font.AtlasId(), {font.WhiteU0(), font.WhiteV0()},
                             {font.WhiteU1(), font.WhiteV1()});
      }
      sprites.FlushWorld(queue, renderer, camera);

      queueB->BeginFrame(splitPassB);
      spritesB->BeginFrame();
      world.Extract(*secondaryCamera, *queueB, renderer, *spritesB);
      drawParticles(*spritesB);
      if (opt.debug) {
        debugDraw.BeginFrame();
        BuildDebugAabbs(world, debugDraw);
        debugDraw.FlushWorld(*spritesB, *secondaryCamera, font.AtlasId(), {font.WhiteU0(), font.WhiteV0()},
                             {font.WhiteU1(), font.WhiteV1()});
      }
      spritesB->FlushWorld(*queueB, renderer, *secondaryCamera);

      BuildUi(sprites, font, world.HudText(), lastFrameStats, lastSortMicros, swapchainDesc.size);
      // 中缝：2px 细 quad，避免左右画面直接相接。
      sprites.AddScreenSprite(stratum::rhi::layer::kOverlay, font.AtlasId(), {halfWidth - 1.0f, 0.0f},
                              {2.0f, height}, 0.0f, {0.08f, 0.1f, 0.13f, 0.65f},
                              {font.WhiteU0(), font.WhiteV0()}, {font.WhiteU1(), font.WhiteV1()});
      uiQueue.BeginFrame(uiPass);
      sprites.FlushScreen(uiQueue, renderer, swapchainDesc.size);

      rhi->SetViewport(cmd, {0.0f, 0.0f, halfWidth, height, 0.0f, 1.0f});
      renderer.UploadFrameConstants(cmd, camera, world.Lights());
      stratum::rhi::Stats leftStats;
      queue.Flush(*rhi, cmd, leftStats);

      rhi->SetViewport(cmd, {halfWidth, 0.0f, halfWidth, height, 0.0f, 1.0f});
      renderer.UploadFrameConstants(cmd, *secondaryCamera, world.Lights());
      stratum::rhi::Stats rightStats;
      queueB->Flush(*rhi, cmd, rightStats);

      rhi->SetViewport(cmd, {0.0f, 0.0f, width, height, 0.0f, 1.0f});
      stratum::rhi::Stats uiStats;
      uiQueue.Flush(*rhi, cmd, uiStats);

      AddStats(&frameStats, leftStats);
      AddStats(&frameStats, rightStats);
      AddStats(&frameStats, uiStats);
      sortMicros = queue.LastSortMicros() + queueB->LastSortMicros() + uiQueue.LastSortMicros();
    } else if (!postProcess) {
      queue.BeginFrame(pass);
      sprites.BeginFrame();
      world.Extract(camera, queue, renderer, sprites);
      drawParticles(sprites);
      if (opt.debug) {
        debugDraw.BeginFrame();
        BuildDebugAabbs(world, debugDraw);
        debugDraw.FlushWorld(sprites, camera, font.AtlasId(), {font.WhiteU0(), font.WhiteV0()},
                             {font.WhiteU1(), font.WhiteV1()});
      }
      sprites.FlushWorld(queue, renderer, camera);
      BuildUi(sprites, font, world.HudText(), lastFrameStats, lastSortMicros, swapchainDesc.size);
      sprites.FlushScreen(queue, renderer, swapchainDesc.size);
      renderer.UploadFrameConstants(cmd, camera, world.Lights());

      rhi->SetViewport(cmd, {0.0f, 0.0f, width, height, 0.0f, 1.0f});

      queue.Flush(*rhi, cmd, frameStats);
      sortMicros = queue.LastSortMicros() + uiQueue.LastSortMicros();
    } else {
      // P1：世界（含世界 2D）→ 离屏 → Post；UI 在 Post 之后单独一个 pass（不受 tonemap 影响）。
      queue.BeginFrame(pass);
      sprites.BeginFrame();
      world.Extract(camera, queue, renderer, sprites);
      drawParticles(sprites);
      if (opt.debug) {
        debugDraw.BeginFrame();
        BuildDebugAabbs(world, debugDraw);
        debugDraw.FlushWorld(sprites, camera, font.AtlasId(), {font.WhiteU0(), font.WhiteV0()},
                             {font.WhiteU1(), font.WhiteV1()});
      }
      sprites.FlushWorld(queue, renderer, camera);
      BuildUi(sprites, font, world.HudText(), lastFrameStats, lastSortMicros, swapchainDesc.size);
      uiQueue.BeginFrame(uiPass);
      sprites.FlushScreen(uiQueue, renderer, swapchainDesc.size);
      renderer.UploadFrameConstants(cmd, camera, world.Lights());

      rhi->SetViewport(cmd, {0.0f, 0.0f, width, height, 0.0f, 1.0f});

      stratum::rhi::Stats worldStats;
      queue.Flush(*rhi, cmd, worldStats);
      postProcess->Render(cmd);
      stratum::rhi::Stats uiStats;
      uiQueue.Flush(*rhi, cmd, uiStats);
      AddStats(&frameStats, worldStats);
      AddStats(&frameStats, uiStats);
      sortMicros = queue.LastSortMicros() + uiQueue.LastSortMicros();
    }
    printer.Tick(frameStats, sortMicros, dt);
    lastFrameStats = frameStats;
    lastSortMicros = sortMicros;
    AddStats(&totalStats, frameStats);

    if (editorUi) editorUi->EndFrameAndRender();

    const bool captureNow = !opt.capture.empty() && !captured &&
                            (opt.frames == 0 ? frame == 0 : frame + 1 == opt.frames);
    if (captureNow) {
      std::vector<std::uint8_t> pixels;
      stratum::rhi::Extent2D size{};
      if (rhi->ReadBackBuffer(pixels, size) &&
          stratum::asset::WritePng(opt.capture, size.width, size.height, pixels.data(), true)) {
        std::printf("stratum: captured %s (%ux%u)\n", opt.capture.c_str(), size.width, size.height);
        captured = true;
      }
    }

    rhi->EndFrame(cmd);
    ++frame;
  }

  rhi->WaitIdle();
  if (editorUi) editorUi->Shutdown();
  if (postProcess) postProcess->Shutdown();
  if (spritesB) spritesB->Shutdown();
  sprites.Shutdown();
  font.Destroy(*rhi);
  rhi->Destroy(atlas.texture);
  rhi->Destroy(atlas.sampler);
  renderer.Shutdown();
  std::printf(
      "stratum: backend=%s frames=%u queue draws=%u passes=%u pipes=%u verts=%llu saturated=%u "
      "screenViolations=%u nanDepth=%u\n",
      opt.backend.c_str(), frame, totalStats.draws, totalStats.passes, totalStats.pipelineSwitches,
      static_cast<unsigned long long>(totalStats.vertices), totalStats.indexSaturated,
      totalStats.screenDepthViolation, totalStats.nanDepth);
  return 0;
}
