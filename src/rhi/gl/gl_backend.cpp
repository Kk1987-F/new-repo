// GL 4.6 core 后端（P0 唯一真实后端）。所有 GL 调用被限制在本文件与 gl_convert.cpp。
#include "gl_backend.h"

#include <cstdio>
#include <cstring>
#include <string>
#include <unordered_map>
#include <vector>

#include <GLFW/glfw3.h>

#include "gl_private.h"

namespace stratum::rhi {
namespace {

using namespace gl;  // NOLINT：GL 符号仅限本目录

constexpr std::uint64_t kKindMask = 0xFF00000000000000ull;
constexpr std::uint64_t kGenerationMask = 0x00FFFF0000000000ull;
constexpr std::uint64_t kIndexMask = 0x000000FFFFFFFFFFull;
constexpr std::uint32_t kUniformBytes = 256;

// P2 分段计时（与 Vulkan 后端同构）：槽位 0 为整帧 elapsed，槽位 1 为整帧结束时间戳，
// 之后每个 pass 一对 GL_TIMESTAMP（时间戳不能与 elapsed 查询嵌套，因此不用 BeginQuery）。
constexpr std::uint32_t kMaxPassTimestamps = 32;
constexpr std::uint32_t kTimestampBase = 2;
constexpr std::uint32_t kQueriesPerFrame = kTimestampBase + kMaxPassTimestamps * 2;
constexpr std::uint32_t kGpuQuerySlots = 2;

// pass 语义由附件/深度/顺序推断（上层不传 pass 名，接口冻结），与 Vulkan 后端一致。
enum class PassLabel : std::uint8_t { Scene = 0, Post, PostFinal, Ui, SceneUi, Other, Count };
constexpr std::uint32_t kPassLabelCount = static_cast<std::uint32_t>(PassLabel::Count);

const char* PassLabelName(PassLabel label) {
  switch (label) {
    case PassLabel::Scene: return "scene";
    case PassLabel::Post: return "post";
    case PassLabel::PostFinal: return "post-final";
    case PassLabel::Ui: return "ui";
    case PassLabel::SceneUi: return "scene+ui";
    default: return "pass";
  }
}

template <typename T>
class Pool {
 public:
  Handle Create(HandleKind kind, const T& value) {
    std::uint32_t index = 0;
    if (!m_free.empty()) {
      index = m_free.back();
      m_free.pop_back();
      m_slots[index].value = value;
      m_slots[index].alive = true;
    } else {
      index = static_cast<std::uint32_t>(m_slots.size());
      Slot slot;
      slot.value = value;
      slot.alive = true;
      m_slots.push_back(slot);
    }
    return (std::uint64_t(kind) << 56) | (std::uint64_t(m_slots[index].generation) << 40) | index;
  }

  T* Get(Handle handle, HandleKind kind) {
    if (handle == kInvalidHandle) return nullptr;
    if ((handle & kKindMask) != (std::uint64_t(kind) << 56)) return nullptr;
    const std::uint32_t index = static_cast<std::uint32_t>(handle & kIndexMask);
    if (index >= m_slots.size()) return nullptr;
    Slot& slot = m_slots[index];
    if (!slot.alive) return nullptr;
    if ((handle & kGenerationMask) != (std::uint64_t(slot.generation) << 40)) return nullptr;
    return &slot.value;
  }

  bool Release(Handle handle, HandleKind kind, T* out) {
    T* value = Get(handle, kind);
    if (value == nullptr) return false;
    if (out != nullptr) *out = *value;
    const std::uint32_t index = static_cast<std::uint32_t>(handle & kIndexMask);
    Slot& slot = m_slots[index];
    slot.alive = false;
    slot.value = T{};
    ++slot.generation;
    if (slot.generation == 0) slot.generation = 1;
    m_free.push_back(index);
    return true;
  }

  template <typename Fn>
  void ForEachAlive(Fn&& fn) {
    for (auto& slot : m_slots) {
      if (slot.alive) fn(slot.value);
    }
  }

  void Clear() {
    m_slots.clear();
    m_free.clear();
  }

 private:
  struct Slot {
    T value{};
    std::uint16_t generation = 1;
    bool alive = false;
  };
  std::vector<Slot> m_slots;
  std::vector<std::uint32_t> m_free;
};

struct BufferRes {
  GLuint id = 0;
  std::uint64_t size = 0;
  BufferUsage usage = BufferUsage::Vertex;
  bool cpuVisible = false;
};

struct TextureRes {
  GLuint id = 0;
  Extent2D size{};
};

struct SamplerRes {
  GLuint id = 0;
};

struct ShaderRes {
  GLuint id = 0;
};

struct PipelineRes {
  GLuint program = 0;
  GLuint vao = 0;
  VertexLayout layout{};
  CompareOp depthTest = CompareOp::Less;
  bool depthWrite = true;
  BlendMode blend = BlendMode::Opaque;
  CullMode cull = CullMode::Back;
  Topology topology = Topology::TriangleList;
};

struct CmdRes {
  int reserved = 0;
};

struct RenderTarget {
  GLuint framebuffer = 0;
  GLuint depth = 0;
};

class GLBackend final : public IRHI {
 public:
  explicit GLBackend(const SwapchainDesc& desc) : m_window(static_cast<GLFWwindow*>(desc.nativeWindow)) {
    m_extent = desc.size;
    if (m_window != nullptr) {
      glfwMakeContextCurrent(m_window);
      int width = 0;
      int height = 0;
      glfwGetFramebufferSize(m_window, &width, &height);
      if (width > 0 && height > 0) {
        m_extent.width = static_cast<std::uint32_t>(width);
        m_extent.height = static_cast<std::uint32_t>(height);
      }
      glfwSwapInterval(desc.vsync ? 1 : 0);
    }
  }

  ~GLBackend() override { Shutdown(); }

  bool Initialize() {
    if (m_window == nullptr) {
      std::fprintf(stderr, "stratum/gl: 需要 SwapchainDesc::nativeWindow（GLFWwindow*）\n");
      return false;
    }
    std::string missing;
    const auto loader = [](const char* name) -> void* {
      return reinterpret_cast<void*>(glfwGetProcAddress(name));
    };
    if (!LoadGLApi(loader, &missing)) {
      std::fprintf(stderr, "stratum/gl: 缺少 GL 4.6 core 函数: %s\n", missing.c_str());
      return false;
    }

    const auto* vendor = Api().GetString(kVendor);
    const auto* renderer = Api().GetString(kRenderer);
    const auto* version = Api().GetString(kVersion);
    std::printf("stratum/gl: vendor=%s renderer=%s version=%s\n", vendor ? reinterpret_cast<const char*>(vendor) : "?",
                renderer ? reinterpret_cast<const char*>(renderer) : "?",
                version ? reinterpret_cast<const char*>(version) : "?");

    GLint maxTexture = 0;
    Api().GetIntegerv(kMaxTextureSize, &maxTexture);
    m_caps.maxTextureSize = static_cast<std::uint32_t>(maxTexture < 0 ? 0 : maxTexture);
    m_caps.maxDrawBuffers = 1;

    Api().PixelStorei(kUnpackAlignment, 1);
    Api().PixelStorei(kPackAlignment, 1);
    Api().ActiveTexture(kTexture0);

    Api().GenBuffers(1, &m_frameUbo);
    Api().BindBuffer(kUniformBuffer, m_frameUbo);
    Api().BufferData(kUniformBuffer, kUniformBytes, nullptr, kDynamicDraw);
    Api().BindBufferBase(kUniformBuffer, 0, m_frameUbo);

    Api().GenBuffers(1, &m_pushUbo);
    Api().BindBuffer(kUniformBuffer, m_pushUbo);
    Api().BufferData(kUniformBuffer, kUniformBytes, nullptr, kDynamicDraw);
    Api().BindBufferBase(kUniformBuffer, 1, m_pushUbo);
    Api().BindBuffer(kUniformBuffer, 0);

    m_backBuffer = m_textures.Create(HandleKind::Texture, TextureRes{0, m_extent});
    m_command = m_commands.Create(HandleKind::CommandBuffer, CmdRes{});
    // P2 GPU timer：双槽轮转（整帧 elapsed + 逐 pass GL_TIMESTAMP），避免每帧阻塞等待。
    if (Api().GenQueries != nullptr && Api().QueryCounter != nullptr) {
      Api().GenQueries(static_cast<GLsizei>(kGpuQuerySlots * kQueriesPerFrame), m_gpuQueries);
    }
    m_valid = true;
    return true;
  }

  void Shutdown() {
    if (!m_valid) return;
    WaitIdle();
    for (auto& [textureId, target] : m_renderTargets) {
      (void)textureId;
      if (target.framebuffer != 0) Api().DeleteFramebuffers(1, &target.framebuffer);
      if (target.depth != 0) Api().DeleteRenderbuffers(1, &target.depth);
    }
    m_renderTargets.clear();
    m_pipelines.ForEachAlive([](const PipelineRes& p) {
      if (p.vao != 0) Api().DeleteVertexArrays(1, &p.vao);
      if (p.program != 0) Api().DeleteProgram(p.program);
    });
    m_textures.ForEachAlive([](const TextureRes& t) {
      if (t.id != 0) Api().DeleteTextures(1, &t.id);
    });
    m_buffers.ForEachAlive([](const BufferRes& b) {
      if (b.id != 0) Api().DeleteBuffers(1, &b.id);
    });
    m_samplers.ForEachAlive([](const SamplerRes& s) {
      if (s.id != 0) Api().DeleteSamplers(1, &s.id);
    });
    m_shaders.ForEachAlive([](const ShaderRes& s) {
      if (s.id != 0) Api().DeleteShader(s.id);
    });
    if (m_frameUbo != 0) Api().DeleteBuffers(1, &m_frameUbo);
    if (m_pushUbo != 0) Api().DeleteBuffers(1, &m_pushUbo);
    if (m_gpuQueries[0] != 0 && Api().DeleteQueries != nullptr) {
      Api().DeleteQueries(static_cast<GLsizei>(kGpuQuerySlots * kQueriesPerFrame), m_gpuQueries);
    }
    m_gpuQueries[0] = 0;
    m_gpuQueries[1] = 0;
    m_pipelines.Clear();
    m_textures.Clear();
    m_buffers.Clear();
    m_samplers.Clear();
    m_shaders.Clear();
    m_commands.Clear();
    m_valid = false;
  }

  BackendKind Kind() const override { return BackendKind::OpenGL; }
  const Caps& GetCaps() const override { return m_caps; }
  const Stats& GetStats() const override { return m_stats; }
  Handle GetBackBuffer() const override { return m_backBuffer; }

  Handle CreateBuffer(const BufferDesc& desc) override {
    BufferRes res;
    res.size = desc.size;
    res.usage = desc.usage;
    res.cpuVisible = desc.memory == MemoryUsage::CpuVisible;
    Api().GenBuffers(1, &res.id);
    const GLenum target = ToGLBufferTarget(desc.usage);
    Api().BindBuffer(target, res.id);
    Api().BufferData(target, static_cast<GLsizeiptr>(desc.size), nullptr, ToGLBufferUsageHint(desc.usage, desc.memory));
    Api().BindBuffer(target, 0);
    return m_buffers.Create(HandleKind::Buffer, res);
  }

  void WriteBuffer(Handle buffer, std::uint64_t offset, const void* src, std::uint64_t bytes) override {
    BufferRes* res = m_buffers.Get(buffer, HandleKind::Buffer);
    if (res == nullptr || src == nullptr || bytes == 0) return;
    if (offset + bytes > res->size) {
      std::fprintf(stderr, "stratum/gl: WriteBuffer 越界 (offset=%llu bytes=%llu size=%llu)\n",
                   static_cast<unsigned long long>(offset), static_cast<unsigned long long>(bytes),
                   static_cast<unsigned long long>(res->size));
      return;
    }
    const GLenum target = ToGLBufferTarget(res->usage);
    Api().BindBuffer(target, res->id);
    Api().BufferSubData(target, static_cast<GLintptr>(offset), static_cast<GLsizeiptr>(bytes), src);
    Api().BindBuffer(target, 0);
  }

  Handle CreateTexture(const TextureDesc& desc) override {
    TextureRes res;
    res.size = desc.size;
    Api().GenTextures(1, &res.id);
    Api().BindTexture(kTexture2D, res.id);
    Api().TexParameteri(kTexture2D, kTextureMinFilter, static_cast<GLint>(kLinear));
    Api().TexParameteri(kTexture2D, kTextureMagFilter, static_cast<GLint>(kLinear));
    Api().TexParameteri(kTexture2D, kTextureWrapS, static_cast<GLint>(kClampToEdge));
    Api().TexParameteri(kTexture2D, kTextureWrapT, static_cast<GLint>(kClampToEdge));
    Api().TexImage2D(kTexture2D, 0, ToGLInternalFormat(desc.format), static_cast<GLsizei>(desc.size.width),
                     static_cast<GLsizei>(desc.size.height), 0, ToGLFormat(desc.format), ToGLType(desc.format),
                     desc.pixels);
    Api().BindTexture(kTexture2D, 0);
    return m_textures.Create(HandleKind::Texture, res);
  }

  Handle CreateSampler(const SamplerDesc& desc) override {
    SamplerRes res;
    Api().GenSamplers(1, &res.id);
    Api().SamplerParameteri(res.id, kTextureMinFilter, static_cast<GLint>(desc.linear ? kLinear : kNearest));
    Api().SamplerParameteri(res.id, kTextureMagFilter, static_cast<GLint>(desc.linear ? kLinear : kNearest));
    Api().SamplerParameteri(res.id, kTextureWrapS, static_cast<GLint>(desc.repeat ? kRepeat : kClampToEdge));
    Api().SamplerParameteri(res.id, kTextureWrapT, static_cast<GLint>(desc.repeat ? kRepeat : kClampToEdge));
    return m_samplers.Create(HandleKind::Sampler, res);
  }

  Handle CreateShader(const ShaderDesc& desc) override {
    if (desc.encoding != ShaderEncoding::GLSL_Text) {
      std::fprintf(stderr, "stratum/gl: P0 只接受 GLSL_Text（ShaderDesc::encoding）\n");
      return kInvalidHandle;
    }
    if (desc.code == nullptr || desc.codeSize == 0) return kInvalidHandle;
    const GLenum stage = desc.stage == ShaderStage::Vertex ? kVertexShader : kFragmentShader;
    ShaderRes res;
    res.id = Api().CreateShader(stage);
    const auto* source = static_cast<const GLchar*>(desc.code);
    const GLint length = static_cast<GLint>(desc.codeSize);
    Api().ShaderSource(res.id, 1, &source, &length);
    Api().CompileShader(res.id);
    GLint status = 0;
    Api().GetShaderiv(res.id, kCompileStatus, &status);
    if (status == 0) {
      GLint logLength = 0;
      Api().GetShaderiv(res.id, kInfoLogLength, &logLength);
      std::string log(static_cast<std::size_t>(logLength) + 1, '\0');
      Api().GetShaderInfoLog(res.id, logLength + 1, nullptr, log.data());
      std::fprintf(stderr, "stratum/gl: shader 编译失败 (%s)\n%s\n", desc.debugName ? desc.debugName : "?",
                   log.c_str());
      Api().DeleteShader(res.id);
      return kInvalidHandle;
    }
    return m_shaders.Create(HandleKind::Shader, res);
  }

  Handle CreatePipeline(const PipelineDesc& desc) override {
    ShaderRes* vs = m_shaders.Get(desc.vertexShader, HandleKind::Shader);
    ShaderRes* fs = m_shaders.Get(desc.fragmentShader, HandleKind::Shader);
    if (vs == nullptr || fs == nullptr) {
      std::fprintf(stderr, "stratum/gl: pipeline 缺少有效 shader (%s)\n", desc.debugName ? desc.debugName : "?");
      return kInvalidHandle;
    }
    PipelineRes res;
    res.program = Api().CreateProgram();
    Api().AttachShader(res.program, vs->id);
    Api().AttachShader(res.program, fs->id);
    Api().LinkProgram(res.program);
    GLint status = 0;
    Api().GetProgramiv(res.program, kLinkStatus, &status);
    if (status == 0) {
      GLint logLength = 0;
      Api().GetProgramiv(res.program, kInfoLogLength, &logLength);
      std::string log(static_cast<std::size_t>(logLength) + 1, '\0');
      Api().GetProgramInfoLog(res.program, logLength + 1, nullptr, log.data());
      std::fprintf(stderr, "stratum/gl: pipeline 链接失败 (%s)\n%s\n", desc.debugName ? desc.debugName : "?",
                   log.c_str());
      Api().DeleteProgram(res.program);
      return kInvalidHandle;
    }
    Api().GenVertexArrays(1, &res.vao);
    Api().UseProgram(res.program);
    const GLint texLocation = Api().GetUniformLocation(res.program, "uTex");
    if (texLocation >= 0) Api().Uniform1i(texLocation, 0);
    Api().UseProgram(0);
    res.layout = desc.layout;
    res.depthTest = desc.depthTest;
    res.depthWrite = desc.depthWrite;
    res.blend = desc.blend;
    res.cull = desc.cull;
    res.topology = desc.topology;
    return m_pipelines.Create(HandleKind::Pipeline, res);
  }

  void Destroy(Handle handle) override {
    if (handle == kInvalidHandle) return;
    switch (static_cast<HandleKind>(handle >> 56)) {
      case HandleKind::Buffer: {
        BufferRes res;
        if (m_buffers.Release(handle, HandleKind::Buffer, &res) && res.id != 0) Api().DeleteBuffers(1, &res.id);
        break;
      }
      case HandleKind::Texture: {
        TextureRes res;
        if (m_textures.Release(handle, HandleKind::Texture, &res)) {
          const auto found = m_renderTargets.find(res.id);
          if (found != m_renderTargets.end()) {
            if (found->second.framebuffer != 0) Api().DeleteFramebuffers(1, &found->second.framebuffer);
            if (found->second.depth != 0) Api().DeleteRenderbuffers(1, &found->second.depth);
            m_renderTargets.erase(found);
          }
          if (res.id != 0) Api().DeleteTextures(1, &res.id);
        }
        break;
      }
      case HandleKind::Sampler: {
        SamplerRes res;
        if (m_samplers.Release(handle, HandleKind::Sampler, &res) && res.id != 0) Api().DeleteSamplers(1, &res.id);
        break;
      }
      case HandleKind::Shader: {
        ShaderRes res;
        if (m_shaders.Release(handle, HandleKind::Shader, &res) && res.id != 0) Api().DeleteShader(res.id);
        break;
      }
      case HandleKind::Pipeline: {
        PipelineRes res;
        if (m_pipelines.Release(handle, HandleKind::Pipeline, &res)) {
          if (res.vao != 0) Api().DeleteVertexArrays(1, &res.vao);
          if (res.program != 0) Api().DeleteProgram(res.program);
        }
        break;
      }
      case HandleKind::CommandBuffer:
        m_commands.Release(handle, HandleKind::CommandBuffer, nullptr);
        break;
      default:
        break;
    }
  }

  Handle BeginFrame() override {
    m_stats = Stats{};
    m_boundPipeline = kInvalidHandle;
    m_boundVertexBuffer = kInvalidHandle;
    m_passIndexInFrame = 0;
    m_lastPassBackbuffer = false;
    if (m_gpuQueries[0] != 0) {
      m_gpuQueryFrame[m_gpuQueryIndex] = m_gpuFrameCount;
      const std::uint32_t base = static_cast<std::uint32_t>(m_gpuQueryIndex) * kQueriesPerFrame;
      Api().BeginQuery(kTimeElapsed, m_gpuQueries[base]);
      Api().QueryCounter(m_gpuQueries[base + 1], kTimestamp);
    }
    return m_command;
  }

  void BeginRenderPass(Handle cmd, const RenderPassDesc& desc) override {
    (void)cmd;
    ++m_stats.passes;
    if (m_gpuQueries[0] != 0 && m_passIndexInFrame < kMaxPassTimestamps) {
      const bool backbuffer = desc.colorTarget == kInvalidHandle || desc.colorTarget == m_backBuffer;
      const std::uint32_t base = static_cast<std::uint32_t>(m_gpuQueryIndex) * kQueriesPerFrame;
      Api().QueryCounter(m_gpuQueries[base + kTimestampBase + m_passIndexInFrame * 2], kTimestamp);
      m_gpuPassLabels[m_gpuQueryIndex][m_passIndexInFrame] =
          static_cast<std::uint8_t>(ClassifyPass(backbuffer, desc.depthEnabled));
      m_lastPassBackbuffer = backbuffer;
    }
    GLuint framebuffer = 0;
    if (desc.colorTarget != kInvalidHandle && desc.colorTarget != m_backBuffer) {
      TextureRes* texture = m_textures.Get(desc.colorTarget, HandleKind::Texture);
      if (texture != nullptr) framebuffer = AcquireRenderTarget(texture);
    }
    Api().BindFramebuffer(kFramebuffer, framebuffer);
    // 视口由上层 SetViewport 显式设置（P2 分屏需要在 pass 内切换左右半屏）。
    if (desc.clearColor) {
      Api().ClearColor(desc.clearColorValue[0], desc.clearColorValue[1], desc.clearColorValue[2],
                       desc.clearColorValue[3]);
    }
    GLbitfield bits = 0;
    if (desc.clearColor) bits |= kColorBufferBit;
    if (desc.depthEnabled && desc.clearDepth) {
      Api().DepthMask(kTrue);
      Api().ClearDepth(static_cast<double>(desc.clearDepthValue));
      bits |= kDepthBufferBit;
    }
    if (bits != 0) Api().Clear(bits);
  }

  void SetViewport(Handle cmd, const Viewport& viewport) override {
    (void)cmd;
    Api().Viewport(static_cast<GLint>(viewport.x), static_cast<GLint>(viewport.y),
                   static_cast<GLsizei>(viewport.width), static_cast<GLsizei>(viewport.height));
    Api().DepthRange(static_cast<double>(viewport.minDepth), static_cast<double>(viewport.maxDepth));
  }

  void SetFrameConstants(Handle cmd, const void* data, std::uint32_t bytes) override {
    (void)cmd;
    UploadUniform(m_frameUbo, data, bytes);
  }

  void SetPushConstants(Handle cmd, const void* data, std::uint32_t bytes) override {
    (void)cmd;
    UploadUniform(m_pushUbo, data, bytes);
  }

  void BindPipeline(Handle cmd, Handle pipeline) override {
    (void)cmd;
    PipelineRes* res = m_pipelines.Get(pipeline, HandleKind::Pipeline);
    if (res == nullptr) {
      std::fprintf(stderr, "stratum/gl: BindPipeline 收到无效句柄 0x%llX\n", static_cast<unsigned long long>(pipeline));
      return;
    }
    if (m_boundPipeline != pipeline) ++m_stats.pipelineSwitches;
    m_boundPipeline = pipeline;
    Api().UseProgram(res->program);
    Api().BindVertexArray(res->vao);
    if (res->depthTest == CompareOp::Always) {
      Api().Disable(kDepthTest);
    } else {
      Api().Enable(kDepthTest);
      Api().DepthFunc(ToGLCompare(res->depthTest));
    }
    Api().DepthMask(res->depthWrite ? kTrue : kFalse);
    if (res->blend == BlendMode::Alpha) {
      Api().Enable(kBlend);
      Api().BlendFunc(kSrcAlpha, kOneMinusSrcAlpha);
    } else if (res->blend == BlendMode::Add) {
      Api().Enable(kBlend);
      Api().BlendFunc(kOne, kOne);
    } else {
      Api().Disable(kBlend);
    }
    if (res->cull == CullMode::None) {
      Api().Disable(kCullFace);
    } else {
      Api().Enable(kCullFace);
      Api().CullFace(res->cull == CullMode::Back ? kBack : kFront);
    }
    Api().FrontFace(kCCW);
  }

  void BindVertexBuffer(Handle cmd, Handle buffer) override {
    (void)cmd;
    BufferRes* res = m_buffers.Get(buffer, HandleKind::Buffer);
    PipelineRes* pipeline = m_pipelines.Get(m_boundPipeline, HandleKind::Pipeline);
    if (res == nullptr || pipeline == nullptr) return;
    m_boundVertexBuffer = buffer;
    Api().BindBuffer(kArrayBuffer, res->id);
    for (std::uint8_t i = 0; i < pipeline->layout.count; ++i) {
      const VertexAttribute& attr = pipeline->layout.attrs[i];
      Api().EnableVertexAttribArray(attr.location);
      Api().VertexAttribPointer(attr.location, attr.components, kFloat, attr.normalized ? kTrue : kFalse,
                                static_cast<GLsizei>(pipeline->layout.stride),
                                reinterpret_cast<const void*>(static_cast<std::uintptr_t>(attr.byteOffset)));
    }
  }

  void BindTexture(Handle cmd, Handle texture, Handle sampler) override {
    (void)cmd;
    TextureRes* tex = m_textures.Get(texture, HandleKind::Texture);
    SamplerRes* smp = m_samplers.Get(sampler, HandleKind::Sampler);
    Api().ActiveTexture(kTexture0);
    Api().BindTexture(kTexture2D, tex != nullptr ? tex->id : 0);
    Api().BindSampler(0, smp != nullptr ? smp->id : 0);
  }

  void DrawIndexed(Handle cmd, const DrawIndexedDesc& desc) override {
    (void)cmd;
    PipelineRes* pipeline = m_pipelines.Get(m_boundPipeline, HandleKind::Pipeline);
    BufferRes* index = m_buffers.Get(desc.indexBuffer, HandleKind::Buffer);
    if (pipeline == nullptr || index == nullptr || m_boundVertexBuffer == kInvalidHandle) {
      std::fprintf(stderr, "stratum/gl: DrawIndexed 状态不完整（pipeline/vb/ib）\n");
      return;
    }
    Api().BindBuffer(kElementArrayBuffer, index->id);
    const GLenum mode = ToGLTopology(pipeline->topology);
    const void* offset = reinterpret_cast<const void*>(static_cast<std::uintptr_t>(desc.firstIndex * sizeof(std::uint32_t)));
    Api().DrawElementsBaseVertex(mode, static_cast<GLsizei>(desc.indexCount), kUnsignedInt, offset, desc.vertexOffset);
    ++m_stats.draws;
    m_stats.vertices += desc.indexCount;
  }

  void EndRenderPass(Handle cmd) override {
    (void)cmd;
    if (m_gpuQueries[0] != 0 && m_passIndexInFrame < kMaxPassTimestamps) {
      const std::uint32_t base = static_cast<std::uint32_t>(m_gpuQueryIndex) * kQueriesPerFrame;
      Api().QueryCounter(m_gpuQueries[base + kTimestampBase + m_passIndexInFrame * 2 + 1], kTimestamp);
    }
    ++m_passIndexInFrame;
    Api().BindFramebuffer(kFramebuffer, 0);
  }

  void EndFrame(Handle cmd) override {
    (void)cmd;
    if (m_gpuQueries[0] != 0) {
      const std::uint32_t base = static_cast<std::uint32_t>(m_gpuQueryIndex) * kQueriesPerFrame;
      Api().EndQuery(kTimeElapsed);
      Api().QueryCounter(m_gpuQueries[base + 1], kTimestamp);
      m_gpuQueryPassCount[m_gpuQueryIndex] = m_passIndexInFrame;
      m_gpuQueryPending[m_gpuQueryIndex] = true;
      const int readIndex = 1 - m_gpuQueryIndex;
      if (m_gpuQueryPending[readIndex]) {
        const std::uint32_t readBase = static_cast<std::uint32_t>(readIndex) * kQueriesPerFrame;
        const auto readMs = [&](std::uint32_t offset) {
          unsigned long long nanoseconds = 0;
          Api().GetQueryObjectui64v(m_gpuQueries[readBase + offset], kQueryResult, &nanoseconds);
          return static_cast<double>(nanoseconds) * 1e-6;
        };
        const double total = readMs(0);
        double passMs[kPassLabelCount] = {};
        const std::uint32_t passCount = m_gpuQueryPassCount[readIndex];
        for (std::uint32_t i = 0; i < passCount && i < kMaxPassTimestamps; ++i) {
          const double begin = readMs(kTimestampBase + i * 2);
          const double end = readMs(kTimestampBase + i * 2 + 1);
          if (end > begin) passMs[m_gpuPassLabels[readIndex][i]] += end - begin;
        }
        char line[512];
        int written = std::snprintf(line, sizeof(line), "stratum/gl: gpu frame=%u total=%.3fms",
                                    m_gpuQueryFrame[readIndex], total);
        for (std::uint32_t label = 0; label < kPassLabelCount; ++label) {
          if (passMs[label] <= 0.0 || written < 0 || written >= static_cast<int>(sizeof(line))) continue;
          written += std::snprintf(line + written, sizeof(line) - static_cast<std::size_t>(written),
                                   " %s=%.3fms", PassLabelName(static_cast<PassLabel>(label)), passMs[label]);
        }
        std::printf("%s\n", line);
        m_gpuQueryPending[readIndex] = false;
      }
      m_gpuQueryIndex = readIndex;
    }
    ++m_gpuFrameCount;
    if (m_window != nullptr) glfwSwapBuffers(m_window);
  }

  void WaitIdle() override { Api().Finish(); }

  void ResizeSwapchain(Extent2D size) override { m_extent = size; }

  bool ReadBackBuffer(std::vector<std::uint8_t>& rgba, Extent2D& size) override {
    if (m_window == nullptr || m_extent.width == 0 || m_extent.height == 0) return false;
    const std::size_t bytes = static_cast<std::size_t>(m_extent.width) * m_extent.height * 4u;
    rgba.resize(bytes);
    Api().ReadBuffer(kBackBuffer);
    Api().PixelStorei(kPackAlignment, 1);
    Api().ReadPixels(0, 0, static_cast<GLsizei>(m_extent.width), static_cast<GLsizei>(m_extent.height), kRgba,
                     kUnsignedByte, rgba.data());
    size = m_extent;
    return true;
  }

 private:
  GLuint AcquireRenderTarget(TextureRes* texture) {
    const auto found = m_renderTargets.find(texture->id);
    if (found != m_renderTargets.end()) return found->second.framebuffer;
    RenderTarget target;
    Api().GenFramebuffers(1, &target.framebuffer);
    Api().BindFramebuffer(kFramebuffer, target.framebuffer);
    Api().FramebufferTexture2D(kFramebuffer, kColorAttachment0, kTexture2D, texture->id, 0);
    Api().GenRenderbuffers(1, &target.depth);
    Api().BindRenderbuffer(kRenderbuffer, target.depth);
    Api().RenderbufferStorage(kRenderbuffer, kDepthComponent24, static_cast<GLsizei>(texture->size.width),
                              static_cast<GLsizei>(texture->size.height));
    Api().FramebufferRenderbuffer(kFramebuffer, kDepthAttachment, kRenderbuffer, target.depth);
    const GLenum status = Api().CheckFramebufferStatus(kFramebuffer);
    if (status != kFramebufferComplete) {
      std::fprintf(stderr, "stratum/gl: framebuffer incomplete (0x%X, %ux%u)\n", status, texture->size.width,
                   texture->size.height);
    }
    Api().BindFramebuffer(kFramebuffer, 0);
    m_renderTargets.emplace(texture->id, target);
    return target.framebuffer;
  }

  void UploadUniform(GLuint ubo, const void* data, std::uint32_t bytes) {
    if (data == nullptr || bytes == 0 || ubo == 0) return;
    if (bytes > kUniformBytes) {
      std::fprintf(stderr, "stratum/gl: uniform 常量超过 %u 字节\n", kUniformBytes);
      return;
    }
    Api().BindBuffer(kUniformBuffer, ubo);
    Api().BufferSubData(kUniformBuffer, 0, static_cast<GLsizeiptr>(bytes), data);
    Api().BindBuffer(kUniformBuffer, 0);
  }

  // pass 标签推断：离屏+深度=场景，离屏无深度=后处理，backbuffer+深度=场景+UI，
  // 连续第二个 backbuffer 无深度=UI，其余按 post-final。与 Vulkan 后端逐条一致。
  PassLabel ClassifyPass(bool backbuffer, bool depthEnabled) const {
    if (!backbuffer) return depthEnabled ? PassLabel::Scene : PassLabel::Post;
    if (depthEnabled) return PassLabel::SceneUi;
    return m_lastPassBackbuffer ? PassLabel::Ui : PassLabel::PostFinal;
  }

  GLFWwindow* m_window = nullptr;
  bool m_valid = false;
  Extent2D m_extent{};
  Caps m_caps{};
  Stats m_stats{};
  Handle m_backBuffer = kInvalidHandle;
  Handle m_command = kInvalidHandle;
  Handle m_boundPipeline = kInvalidHandle;
  Handle m_boundVertexBuffer = kInvalidHandle;
  GLuint m_frameUbo = 0;
  GLuint m_pushUbo = 0;
  GLuint m_gpuQueries[kGpuQuerySlots * kQueriesPerFrame] = {};
  bool m_gpuQueryPending[kGpuQuerySlots] = {false, false};
  std::uint32_t m_gpuQueryFrame[kGpuQuerySlots] = {0, 0};
  std::uint32_t m_gpuQueryPassCount[kGpuQuerySlots] = {0, 0};
  std::uint8_t m_gpuPassLabels[kGpuQuerySlots][kMaxPassTimestamps] = {};
  std::uint32_t m_passIndexInFrame = 0;
  bool m_lastPassBackbuffer = false;
  int m_gpuQueryIndex = 0;
  std::uint32_t m_gpuFrameCount = 0;
  std::unordered_map<GLuint, RenderTarget> m_renderTargets;

  Pool<BufferRes> m_buffers;
  Pool<TextureRes> m_textures;
  Pool<SamplerRes> m_samplers;
  Pool<ShaderRes> m_shaders;
  Pool<PipelineRes> m_pipelines;
  Pool<CmdRes> m_commands;
};

}  // namespace

std::unique_ptr<IRHI> CreateGLBackend(const SwapchainDesc& desc) {
  auto backend = std::make_unique<GLBackend>(desc);
  if (!backend->Initialize()) return nullptr;
  return backend;
}

}  // namespace stratum::rhi
