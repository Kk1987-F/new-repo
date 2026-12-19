#pragma once
// §8.1：RHI 公共类型。本文件不得出现任何图形 API 专有类型（不变式 I1）。
#include <cstddef>
#include <cstdint>

namespace stratum::rhi {

// 不透明句柄：0 无效、不可解引用、不可算术（不变式 I2）。
using Handle = std::uint64_t;
inline constexpr Handle kInvalidHandle = 0;

enum class BackendKind : std::uint8_t { Null, OpenGL, Vulkan };
enum class HandleKind : std::uint8_t { Swapchain = 1, Buffer, Texture, Sampler, Shader, Pipeline, CommandBuffer };

enum class BufferUsage : std::uint8_t { Vertex, Index, Uniform };
enum class MemoryUsage : std::uint8_t { GpuOnly, CpuVisible };
enum class TextureFormat : std::uint8_t { RGBA8_UNorm, RGBA8_sRGB, R8_UNorm, D24S8 };
enum class CompareOp : std::uint8_t { Never, Less, LEqual, Greater, GEqual, Always };
enum class BlendMode : std::uint8_t { Opaque, Alpha, Add };
enum class CullMode : std::uint8_t { None, Back, Front };
enum class Topology : std::uint8_t { TriangleList, LineList };
enum class ShaderStage : std::uint8_t { Vertex, Fragment };
// 不变式 I7：编码随 ShaderDesc 一起走。P0 只产 GLSL_Text；P2 加 SPIRV，头文件不变。
enum class ShaderEncoding : std::uint8_t { GLSL_Text, SPIRV };

struct Extent2D {
  std::uint32_t width = 0;
  std::uint32_t height = 0;
};

struct BufferDesc {
  std::uint64_t size = 0;
  BufferUsage usage = BufferUsage::Vertex;
  MemoryUsage memory = MemoryUsage::CpuVisible;  // 动态顶点：CpuVisible + WriteBuffer
  const char* debugName = nullptr;
};

struct TextureDesc {
  Extent2D size{};
  TextureFormat format = TextureFormat::RGBA8_sRGB;
  const void* pixels = nullptr;  // 一次性上传源，backend 调用返回后不持有（I2 例外）
  const char* debugName = nullptr;
};

struct SamplerDesc {
  bool linear = true;
  bool repeat = false;
};

struct ShaderDesc {
  ShaderStage stage = ShaderStage::Vertex;
  ShaderEncoding encoding = ShaderEncoding::GLSL_Text;
  const void* code = nullptr;
  std::uint64_t codeSize = 0;
  const char* debugName = nullptr;
};

struct VertexAttribute {
  std::uint8_t location = 0;
  std::uint8_t components = 0;
  bool normalized = false;
  std::uint32_t byteOffset = 0;
};

struct VertexLayout {
  std::uint32_t stride = 0;
  std::uint8_t count = 0;
  VertexAttribute attrs[8]{};
};

// 状态只存在于 Pipeline 对象（不变式 I3）。
struct PipelineDesc {
  Handle vertexShader = kInvalidHandle;
  Handle fragmentShader = kInvalidHandle;
  VertexLayout layout{};
  CompareOp depthTest = CompareOp::Less;
  bool depthWrite = true;
  BlendMode blend = BlendMode::Opaque;
  CullMode cull = CullMode::Back;
  Topology topology = Topology::TriangleList;
  const char* debugName = nullptr;
};

struct SwapchainDesc {
  void* nativeWindow = nullptr;  // OS 窗口句柄，不是 GPU 资源（I2 例外）
  Extent2D size{};
  bool vsync = true;
};

struct Viewport {
  float x = 0;
  float y = 0;
  float width = 0;
  float height = 0;
  float minDepth = 0.0f;
  float maxDepth = 1.0f;
};

struct RenderPassDesc {
  Handle colorTarget = kInvalidHandle;
  bool clearColor = true;
  float clearColorValue[4] = {0.08f, 0.09f, 0.11f, 1.0f};
  bool depthEnabled = true;
  bool clearDepth = true;
  float clearDepthValue = 1.0f;
};

struct DrawIndexedDesc {
  Handle indexBuffer = kInvalidHandle;
  std::uint64_t indexCount = 0;
  std::uint64_t firstIndex = 0;
  std::int32_t vertexOffset = 0;
};

// 帧级常量（std140 布局，GL 侧 UBO binding=0，VK 侧对应同布局 UBO）。
struct FrameConstants {
  float viewProj[16];      // column-major
  float cameraPos[4];      // xyz = 相机世界坐标
  float lightDir[3][4];    // 每盏灯：xyz = 指向光源的单位方向
  float lightColor[3][4];  // 每盏灯：rgb = 颜色，w = 强度
  float ambient[4];        // x = 环境光
};

static_assert(sizeof(FrameConstants) == 192, "FrameConstants must match std140 layout");

// 每次 draw 的常量（std140 布局，GL 侧 UBO binding=1，VK 侧 push constants）。
struct PushConstants {
  float model[16];    // column-major
  float baseColor[4]; // rgba
};

struct Caps {
  std::uint32_t maxTextureSize = 0;
  std::uint32_t maxDrawBuffers = 1;
};

// 队列侧计数与后端诊断共用类型；A4 的判据只认 RenderQueue::Flush 写入的那份。
struct Stats {
  std::uint32_t draws = 0;
  std::uint32_t passes = 0;
  std::uint32_t pipelineSwitches = 0;
  std::uint32_t bufferBinds = 0;
  std::uint32_t queueItems = 0;
  std::uint32_t indexSaturated = 0;
  std::uint32_t unknownLayer = 0;
  std::uint32_t nanDepth = 0;
  std::uint32_t screenDepthViolation = 0;
  std::uint64_t vertices = 0;
};

}  // namespace stratum::rhi
