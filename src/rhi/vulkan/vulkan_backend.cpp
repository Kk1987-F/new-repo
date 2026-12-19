// Vulkan 1.3 后端（P2）。所有 Vulkan 调用被限制在本文件，上层零改动（C1）。
//
// 关键设计（与 GL 后端的差异在此吸收，接口不变）：
// - 动态渲染（VK 1.3 core）：没有 VkRenderPass/VkFramebuffer，pass 状态由
//   BeginRenderPass 直接翻译为 VkRenderingInfo；
// - 上层传 GLSL 文本 + debugName；本后端按 debugName 读取 tools/build_spirv.py
//   预编译的 build/spirv/<debugName>.spv（ShaderDesc::encoding 保持 GLSL_Text）；
// - 每 draw 常量：GL 用 UBO binding=1，VK 用 80 字节 push constants（着色器已变换）；
// - 离屏颜色目标统一停在 VK_IMAGE_LAYOUT_GENERAL，既能当颜色附件又能被采样，
//   避免在动态渲染作用域内做布局转换；每个 pass 开始前插全局内存屏障。
// - 视口使用负高度（GL 的 y 向上语义），front face 相应取 CLOCKWISE。
#include "vulkan_backend.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <string>
#include <unordered_map>
#include <vector>

#define GLFW_INCLUDE_NONE
#include <vulkan/vulkan.h>
#include <GLFW/glfw3.h>

namespace stratum::rhi {
namespace {

constexpr std::uint64_t kKindMask = 0xFF00000000000000ull;
constexpr std::uint64_t kGenerationMask = 0x00FFFF0000000000ull;
constexpr std::uint64_t kIndexMask = 0x000000FFFFFFFFFFull;

// P2 分段计时：query 0/1 是整帧，之后每 pass 一对（TOP/BOTTOM）。
constexpr std::uint32_t kMaxPassTimestamps = 32;
constexpr std::uint32_t kTimestampBase = 2;
constexpr std::uint32_t kTimestampQueryCount = kTimestampBase + kMaxPassTimestamps * 2;

// 帧常量槽位：一帧内可能多次上传（分屏左右相机各一份），而 Vulkan 的 host 写入
// 全部在提交前才被 GPU 看到；每次上传换一个槽避免不同 pass 共用同一份常量。
constexpr std::uint32_t kFrameUboSlotCount = 16;
constexpr std::uint32_t kFrameUboSlotStride = 256;  // ≥ minUniformBufferOffsetAlignment 的规范上限
constexpr std::uint32_t kInvalidFrameUboSlot = 0xFFFFFFFFu;

// pass 标签由附件/深度/顺序推断（上层不传 pass 语义，接口冻结）。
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

  template <typename Fn>
  void ForEachAlive(Fn&& fn) {
    for (auto& slot : m_slots) {
      if (slot.alive) fn(slot.value);
    }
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
  VkBuffer buffer = VK_NULL_HANDLE;
  VkDeviceMemory memory = VK_NULL_HANDLE;
  void* mapped = nullptr;
  std::uint64_t size = 0;
  BufferUsage usage = BufferUsage::Vertex;
};

struct TextureRes {
  VkImage image = VK_NULL_HANDLE;
  VkDeviceMemory memory = VK_NULL_HANDLE;
  VkImageView view = VK_NULL_HANDLE;
  Extent2D size{};
  VkFormat format = VK_FORMAT_UNDEFINED;
  VkImageLayout layout = VK_IMAGE_LAYOUT_UNDEFINED;
  bool swapchain = false;
};

struct SamplerRes {
  VkSampler sampler = VK_NULL_HANDLE;
};

struct ShaderRes {
  VkShaderModule module = VK_NULL_HANDLE;
  std::vector<std::uint32_t> spirv;
  ShaderStage stage = ShaderStage::Vertex;
};

struct PipelineVariant {
  VkFormat colorFormat = VK_FORMAT_UNDEFINED;
  VkFormat depthFormat = VK_FORMAT_UNDEFINED;
  VkPipeline pipeline = VK_NULL_HANDLE;
};

struct PipelineRes {
  std::vector<std::uint32_t> vertexSpirv;
  std::vector<std::uint32_t> fragmentSpirv;
  VertexLayout layout{};
  CompareOp depthTest = CompareOp::Less;
  bool depthWrite = true;
  BlendMode blend = BlendMode::Opaque;
  CullMode cull = CullMode::Back;
  Topology topology = Topology::TriangleList;
  std::vector<PipelineVariant> variants;
};

struct CmdRes {
  int reserved = 0;
};

struct DepthTarget {
  VkImage image = VK_NULL_HANDLE;
  VkDeviceMemory memory = VK_NULL_HANDLE;
  VkImageView view = VK_NULL_HANDLE;
  VkFormat format = VK_FORMAT_UNDEFINED;
  VkImageLayout layout = VK_IMAGE_LAYOUT_UNDEFINED;
};

VkFormat ToVkFormat(TextureFormat format) {
  switch (format) {
    case TextureFormat::RGBA8_UNorm: return VK_FORMAT_R8G8B8A8_UNORM;
    case TextureFormat::RGBA8_sRGB: return VK_FORMAT_R8G8B8A8_SRGB;
    case TextureFormat::R8_UNorm: return VK_FORMAT_R8_UNORM;
    case TextureFormat::D24S8: return VK_FORMAT_D24_UNORM_S8_UINT;
  }
  return VK_FORMAT_R8G8B8A8_UNORM;
}

VkImageAspectFlags AspectFor(VkFormat format) {
  const bool depth = format == VK_FORMAT_D24_UNORM_S8_UINT || format == VK_FORMAT_D32_SFLOAT ||
                     format == VK_FORMAT_D16_UNORM;
  return depth ? VK_IMAGE_ASPECT_DEPTH_BIT : VK_IMAGE_ASPECT_COLOR_BIT;
}

VkFormat AttributeFormat(std::uint8_t components) {
  switch (components) {
    case 1: return VK_FORMAT_R32_SFLOAT;
    case 2: return VK_FORMAT_R32G32_SFLOAT;
    case 3: return VK_FORMAT_R32G32B32_SFLOAT;
    default: return VK_FORMAT_R32G32B32A32_SFLOAT;
  }
}

VkCompareOp ToVkCompare(CompareOp op) {
  switch (op) {
    case CompareOp::Never: return VK_COMPARE_OP_NEVER;
    case CompareOp::Less: return VK_COMPARE_OP_LESS;
    case CompareOp::LEqual: return VK_COMPARE_OP_LESS_OR_EQUAL;
    case CompareOp::Greater: return VK_COMPARE_OP_GREATER;
    case CompareOp::GEqual: return VK_COMPARE_OP_GREATER_OR_EQUAL;
    case CompareOp::Always: return VK_COMPARE_OP_ALWAYS;
  }
  return VK_COMPARE_OP_LESS;
}

VkCullModeFlags ToVkCull(CullMode cull) {
  switch (cull) {
    case CullMode::None: return VK_CULL_MODE_NONE;
    case CullMode::Back: return VK_CULL_MODE_BACK_BIT;
    case CullMode::Front: return VK_CULL_MODE_FRONT_BIT;
  }
  return VK_CULL_MODE_NONE;
}

std::string SpirvDirectory() {
#if defined(_MSC_VER)
  char* env = nullptr;
  size_t length = 0;
  if (_dupenv_s(&env, &length, "STRATUM_SPIRV_DIR") == 0 && env != nullptr) {
    std::string value(env);
    std::free(env);
    if (!value.empty()) return value;
  }
#else
  const char* env = std::getenv("STRATUM_SPIRV_DIR");
  if (env != nullptr && *env != '\0') return env;
#endif
#ifdef STRATUM_SPIRV_DIR
  return STRATUM_SPIRV_DIR;
#else
  return "build/spirv";
#endif
}

std::vector<char> ReadBinaryFile(const std::string& path) {
  std::ifstream file(path, std::ios::binary | std::ios::ate);
  if (!file) return {};
  const std::streamsize size = file.tellg();
  if (size <= 0) return {};
  std::vector<char> data(static_cast<std::size_t>(size));
  file.seekg(0, std::ios::beg);
  file.read(data.data(), size);
  return data;
}

bool EnvFlag(const char* name) {
#if defined(_MSC_VER)
  char* value = nullptr;
  size_t length = 0;
  if (_dupenv_s(&value, &length, name) == 0 && value != nullptr) {
    const bool on = std::strcmp(value, "1") == 0;
    std::free(value);
    return on;
  }
  return false;
#else
  const char* value = std::getenv(name);
  return value != nullptr && std::strcmp(value, "1") == 0;
#endif
}

bool InstanceLayerAvailable(const char* name) {
  std::uint32_t count = 0;
  if (vkEnumerateInstanceLayerProperties(&count, nullptr) != VK_SUCCESS || count == 0) return false;
  std::vector<VkLayerProperties> properties(count);
  vkEnumerateInstanceLayerProperties(&count, properties.data());
  for (const VkLayerProperties& property : properties) {
    if (std::strcmp(property.layerName, name) == 0) return true;
  }
  return false;
}

bool InstanceExtensionAvailable(const char* name) {
  std::uint32_t count = 0;
  if (vkEnumerateInstanceExtensionProperties(nullptr, &count, nullptr) != VK_SUCCESS || count == 0) return false;
  std::vector<VkExtensionProperties> properties(count);
  vkEnumerateInstanceExtensionProperties(nullptr, &count, properties.data());
  for (const VkExtensionProperties& property : properties) {
    if (std::strcmp(property.extensionName, name) == 0) return true;
  }
  return false;
}

VKAPI_ATTR VkBool32 VKAPI_CALL DebugCallback(VkDebugUtilsMessageSeverityFlagBitsEXT severity,
                                             VkDebugUtilsMessageTypeFlagsEXT,
                                             const VkDebugUtilsMessengerCallbackDataEXT* data, void*) {
  if (severity >= VK_DEBUG_UTILS_MESSAGE_SEVERITY_WARNING_BIT_EXT && data != nullptr) {
    std::fprintf(stderr, "stratum/vk validation: %s\n", data->pMessage);
  }
  return VK_FALSE;
}

class VulkanBackend final : public IRHI {
 public:
  explicit VulkanBackend(const SwapchainDesc& desc)
      : m_window(static_cast<GLFWwindow*>(desc.nativeWindow)), m_extent(desc.size), m_vsync(desc.vsync) {}

  ~VulkanBackend() override { Shutdown(); }

  bool Initialize() {
    if (m_window == nullptr) {
      std::fprintf(stderr, "stratum/vk: 需要 SwapchainDesc::nativeWindow（GLFWwindow*）\n");
      return false;
    }
    if (!CreateInstance()) return false;
    if (!PickPhysicalDevice()) return false;
    if (!CreateDevice()) return false;
    if (!CreateCommandResources()) return false;
    if (!CreateDescriptors()) return false;
    if (!CreateSwapchain()) return false;
    if (!CreateDefaultResources()) return false;

    VkPhysicalDeviceProperties properties{};
    vkGetPhysicalDeviceProperties(m_physical, &properties);
    m_caps.maxTextureSize = properties.limits.maxImageDimension2D;
    m_caps.maxDrawBuffers = 1;

    // P2 GPU timestamp：与 GL 的 TIME_ELAPSED 对齐，统计整帧 GPU 时间。
    m_timestampPeriodNs = properties.limits.timestampPeriod;
    std::uint32_t familyCount = 0;
    vkGetPhysicalDeviceQueueFamilyProperties(m_physical, &familyCount, nullptr);
    std::vector<VkQueueFamilyProperties> families(familyCount);
    vkGetPhysicalDeviceQueueFamilyProperties(m_physical, &familyCount, families.data());
    if (m_queueFamily < familyCount && families[m_queueFamily].timestampValidBits > 0 &&
        m_timestampPeriodNs > 0.0f) {
      VkQueryPoolCreateInfo queryInfo{};
      queryInfo.sType = VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO;
      queryInfo.queryType = VK_QUERY_TYPE_TIMESTAMP;
      queryInfo.queryCount = kTimestampQueryCount;
      if (vkCreateQueryPool(m_device, &queryInfo, nullptr, &m_timestampPool) == VK_SUCCESS) {
        m_timestampSupported = true;
      }
    }
    std::printf("stratum/vk: device=%s api=%u.%u.%u timestamp=%s\n", properties.deviceName,
                VK_API_VERSION_MAJOR(properties.apiVersion), VK_API_VERSION_MINOR(properties.apiVersion),
                VK_API_VERSION_PATCH(properties.apiVersion), m_timestampSupported ? "on" : "off");
    m_valid = true;
    return true;
  }

  void Shutdown() {
    if (m_device == VK_NULL_HANDLE) {
      if (m_surface != VK_NULL_HANDLE) vkDestroySurfaceKHR(m_instance, m_surface, nullptr);
      m_surface = VK_NULL_HANDLE;
      DestroyDebugMessenger();
      if (m_instance != VK_NULL_HANDLE) vkDestroyInstance(m_instance, nullptr);
      m_instance = VK_NULL_HANDLE;
      return;
    }
    vkDeviceWaitIdle(m_device);
    if (m_valid) {
      m_pipelines.ForEachAlive([this](const PipelineRes& pipeline) {
        for (const PipelineVariant& variant : pipeline.variants) {
          if (variant.pipeline != VK_NULL_HANDLE) vkDestroyPipeline(m_device, variant.pipeline, nullptr);
        }
      });
      m_pipelines.Clear();
      m_shaders.ForEachAlive([this](const ShaderRes& shader) {
        if (shader.module != VK_NULL_HANDLE) vkDestroyShaderModule(m_device, shader.module, nullptr);
      });
      m_shaders.Clear();
      m_samplers.ForEachAlive([this](const SamplerRes& sampler) {
        if (sampler.sampler != VK_NULL_HANDLE) vkDestroySampler(m_device, sampler.sampler, nullptr);
      });
      m_samplers.Clear();
      m_textures.ForEachAlive([this](const TextureRes& texture) {
        if (texture.swapchain) return;
        if (texture.view != VK_NULL_HANDLE) vkDestroyImageView(m_device, texture.view, nullptr);
        if (texture.image != VK_NULL_HANDLE) vkDestroyImage(m_device, texture.image, nullptr);
        if (texture.memory != VK_NULL_HANDLE) vkFreeMemory(m_device, texture.memory, nullptr);
      });
      m_textures.Clear();
      m_buffers.ForEachAlive([this](const BufferRes& buffer) {
        if (buffer.mapped != nullptr) vkUnmapMemory(m_device, buffer.memory);
        if (buffer.buffer != VK_NULL_HANDLE) vkDestroyBuffer(m_device, buffer.buffer, nullptr);
        if (buffer.memory != VK_NULL_HANDLE) vkFreeMemory(m_device, buffer.memory, nullptr);
      });
      m_buffers.Clear();
      m_commands.Clear();
    }
    for (auto& [handle, depth] : m_depthTargets) {
      (void)handle;
      DestroyDepthTarget(&depth);
    }
    m_depthTargets.clear();
    DestroySwapchainResources();
    if (m_frameUbo != VK_NULL_HANDLE) vkDestroyBuffer(m_device, m_frameUbo, nullptr);
    if (m_frameUboMemory != VK_NULL_HANDLE) vkFreeMemory(m_device, m_frameUboMemory, nullptr);
    m_frameUbo = VK_NULL_HANDLE;
    m_frameUboMemory = VK_NULL_HANDLE;
    m_frameUboMapped = nullptr;
    if (m_descriptorPool != VK_NULL_HANDLE) vkDestroyDescriptorPool(m_device, m_descriptorPool, nullptr);
    if (m_pipelineLayout != VK_NULL_HANDLE) vkDestroyPipelineLayout(m_device, m_pipelineLayout, nullptr);
    if (m_setLayout != VK_NULL_HANDLE) vkDestroyDescriptorSetLayout(m_device, m_setLayout, nullptr);
    if (m_imageAvailable != VK_NULL_HANDLE) vkDestroySemaphore(m_device, m_imageAvailable, nullptr);
    if (m_timestampPool != VK_NULL_HANDLE) vkDestroyQueryPool(m_device, m_timestampPool, nullptr);
    if (m_inFlight != VK_NULL_HANDLE) vkDestroyFence(m_device, m_inFlight, nullptr);
    if (m_commandPool != VK_NULL_HANDLE) vkDestroyCommandPool(m_device, m_commandPool, nullptr);
    m_imageAvailable = VK_NULL_HANDLE;
    m_timestampPool = VK_NULL_HANDLE;
    m_timestampSupported = false;
    m_inFlight = VK_NULL_HANDLE;
    m_commandPool = VK_NULL_HANDLE;
    if (m_surface != VK_NULL_HANDLE) vkDestroySurfaceKHR(m_instance, m_surface, nullptr);
    if (m_device != VK_NULL_HANDLE) vkDestroyDevice(m_device, nullptr);
    m_surface = VK_NULL_HANDLE;
    m_device = VK_NULL_HANDLE;
    DestroyDebugMessenger();
    if (m_instance != VK_NULL_HANDLE) vkDestroyInstance(m_instance, nullptr);
    m_instance = VK_NULL_HANDLE;
    m_valid = false;
  }

  BackendKind Kind() const override { return BackendKind::Vulkan; }
  const Caps& GetCaps() const override { return m_caps; }
  const Stats& GetStats() const override { return m_stats; }
  Handle GetBackBuffer() const override { return m_backBuffer; }

  Handle CreateBuffer(const BufferDesc& desc) override {
    if (desc.size == 0) return kInvalidHandle;
    VkBufferCreateInfo info{};
    info.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
    info.size = desc.size;
    info.usage = desc.usage == BufferUsage::Index     ? VK_BUFFER_USAGE_INDEX_BUFFER_BIT
                 : desc.usage == BufferUsage::Uniform ? VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT
                                                      : VK_BUFFER_USAGE_VERTEX_BUFFER_BIT;
    info.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    VkBuffer buffer = VK_NULL_HANDLE;
    if (vkCreateBuffer(m_device, &info, nullptr, &buffer) != VK_SUCCESS) return kInvalidHandle;

    VkMemoryRequirements requirements{};
    vkGetBufferMemoryRequirements(m_device, buffer, &requirements);
    // P2 单线程/小规模：所有 buffer 常驻 host-visible，WriteBuffer 即 memcpy（I6 的简化实现）。
    std::uint32_t memoryType = FindMemoryType(
        requirements.memoryTypeBits,
        VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
    if (memoryType == UINT32_MAX) {
      memoryType = FindMemoryType(requirements.memoryTypeBits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT);
    }
    if (memoryType == UINT32_MAX) {
      vkDestroyBuffer(m_device, buffer, nullptr);
      std::fprintf(stderr, "stratum/vk: 找不到 host-visible 内存类型 (%s)\n",
                   desc.debugName != nullptr ? desc.debugName : "?");
      return kInvalidHandle;
    }
    BufferRes res;
    res.buffer = buffer;
    res.size = desc.size;
    res.usage = desc.usage;
    VkMemoryAllocateInfo allocate{};
    allocate.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
    allocate.allocationSize = requirements.size;
    allocate.memoryTypeIndex = memoryType;
    if (vkAllocateMemory(m_device, &allocate, nullptr, &res.memory) != VK_SUCCESS ||
        vkBindBufferMemory(m_device, res.buffer, res.memory, 0) != VK_SUCCESS ||
        vkMapMemory(m_device, res.memory, 0, VK_WHOLE_SIZE, 0, &res.mapped) != VK_SUCCESS) {
      std::fprintf(stderr, "stratum/vk: buffer 分配失败 (%s)\n", desc.debugName != nullptr ? desc.debugName : "?");
      if (res.memory != VK_NULL_HANDLE) vkFreeMemory(m_device, res.memory, nullptr);
      vkDestroyBuffer(m_device, buffer, nullptr);
      return kInvalidHandle;
    }
    return m_buffers.Create(HandleKind::Buffer, res);
  }

  void WriteBuffer(Handle buffer, std::uint64_t offset, const void* src, std::uint64_t bytes) override {
    BufferRes* res = m_buffers.Get(buffer, HandleKind::Buffer);
    if (res == nullptr || src == nullptr || bytes == 0) return;
    if (offset + bytes > res->size || res->mapped == nullptr) {
      std::fprintf(stderr, "stratum/vk: WriteBuffer 越界 (offset=%llu bytes=%llu size=%llu)\n",
                   static_cast<unsigned long long>(offset), static_cast<unsigned long long>(bytes),
                   static_cast<unsigned long long>(res->size));
      return;
    }
    std::memcpy(static_cast<std::uint8_t*>(res->mapped) + offset, src, static_cast<std::size_t>(bytes));
  }

  Handle CreateTexture(const TextureDesc& desc) override {
    if (desc.size.width == 0 || desc.size.height == 0) return kInvalidHandle;
    TextureRes res;
    res.size = desc.size;
    res.format = ToVkFormat(desc.format);
    const bool depth = AspectFor(res.format) == VK_IMAGE_ASPECT_DEPTH_BIT;
    res.image = CreateImage(res.format, desc.size,
                            depth ? (VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT)
                                  : (VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT |
                                     VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT),
                            &res.memory);
    if (res.image == VK_NULL_HANDLE) return kInvalidHandle;
    res.view = CreateImageView(res.image, res.format, depth);
    if (res.view == VK_NULL_HANDLE) {
      vkDestroyImage(m_device, res.image, nullptr);
      vkFreeMemory(m_device, res.memory, nullptr);
      return kInvalidHandle;
    }
    res.layout = VK_IMAGE_LAYOUT_UNDEFINED;
    if (desc.pixels != nullptr) {
      UploadTexture(&res, desc.pixels);
      res.layout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    }
    // 无 pixels 的纹理是离屏渲染目标：保持 UNDEFINED，由首次 BeginRenderPass
    // 做显式 UNDEFINED → COLOR_ATTACHMENT 转换（不能假装它已经是 GENERAL）。
    return m_textures.Create(HandleKind::Texture, res);
  }

  Handle CreateSampler(const SamplerDesc& desc) override {
    VkSamplerCreateInfo info{};
    info.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO;
    info.magFilter = desc.linear ? VK_FILTER_LINEAR : VK_FILTER_NEAREST;
    info.minFilter = desc.linear ? VK_FILTER_LINEAR : VK_FILTER_NEAREST;
    info.mipmapMode = desc.linear ? VK_SAMPLER_MIPMAP_MODE_LINEAR : VK_SAMPLER_MIPMAP_MODE_NEAREST;
    info.addressModeU = desc.repeat ? VK_SAMPLER_ADDRESS_MODE_REPEAT : VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    info.addressModeV = info.addressModeU;
    info.addressModeW = info.addressModeU;
    info.minLod = 0.0f;
    info.maxLod = 0.0f;
    info.maxAnisotropy = 1.0f;
    SamplerRes res;
    if (vkCreateSampler(m_device, &info, nullptr, &res.sampler) != VK_SUCCESS) return kInvalidHandle;
    return m_samplers.Create(HandleKind::Sampler, res);
  }

  Handle CreateShader(const ShaderDesc& desc) override {
    ShaderRes res;
    res.stage = desc.stage;
    if (desc.encoding == ShaderEncoding::SPIRV) {
      if (desc.code == nullptr || desc.codeSize < 4) return kInvalidHandle;
      const std::size_t count = static_cast<std::size_t>(desc.codeSize / 4u);
      const auto* words = static_cast<const std::uint32_t*>(desc.code);
      res.spirv.assign(words, words + count);
    } else {
      if (desc.debugName == nullptr || *desc.debugName == '\0') {
        std::fprintf(stderr, "stratum/vk: GLSL_Text 需要 debugName 定位 SPIR-V\n");
        return kInvalidHandle;
      }
      const std::string path = std::string(SpirvDirectory()) + "/" + desc.debugName + ".spv";
      const std::vector<char> bytes = ReadBinaryFile(path);
      if (bytes.size() < 4) {
        std::fprintf(stderr, "stratum/vk: 读取 SPIR-V 失败 (%s)，先运行 tools/build_spirv.py\n", path.c_str());
        return kInvalidHandle;
      }
      const std::size_t count = bytes.size() / sizeof(std::uint32_t);
      res.spirv.resize(count);
      std::memcpy(res.spirv.data(), bytes.data(), count * sizeof(std::uint32_t));
    }
    res.module = CreateShaderModule(res.spirv);
    if (res.module == VK_NULL_HANDLE) return kInvalidHandle;
    return m_shaders.Create(HandleKind::Shader, res);
  }

  Handle CreatePipeline(const PipelineDesc& desc) override {
    ShaderRes* vs = m_shaders.Get(desc.vertexShader, HandleKind::Shader);
    ShaderRes* fs = m_shaders.Get(desc.fragmentShader, HandleKind::Shader);
    if (vs == nullptr || fs == nullptr || vs->spirv.empty() || fs->spirv.empty()) {
      std::fprintf(stderr, "stratum/vk: pipeline 缺少有效 shader (%s)\n", desc.debugName != nullptr ? desc.debugName : "?");
      return kInvalidHandle;
    }
    PipelineRes res;
    res.vertexSpirv = vs->spirv;
    res.fragmentSpirv = fs->spirv;
    res.layout = desc.layout;
    res.depthTest = desc.depthTest;
    res.depthWrite = desc.depthWrite;
    res.blend = desc.blend;
    res.cull = desc.cull;
    res.topology = desc.topology;
    // 变体（颜色/深度格式组合）在首次绑定时按 pass 目标创建。
    return m_pipelines.Create(HandleKind::Pipeline, res);
  }

  void Destroy(Handle handle) override {
    if (handle == kInvalidHandle) return;
    switch (static_cast<HandleKind>(handle >> 56)) {
      case HandleKind::Buffer: {
        BufferRes res;
        if (m_buffers.Release(handle, HandleKind::Buffer, &res)) {
          if (res.mapped != nullptr) vkUnmapMemory(m_device, res.memory);
          if (res.buffer != VK_NULL_HANDLE) vkDestroyBuffer(m_device, res.buffer, nullptr);
          if (res.memory != VK_NULL_HANDLE) vkFreeMemory(m_device, res.memory, nullptr);
        }
        break;
      }
      case HandleKind::Texture: {
        TextureRes res;
        if (m_textures.Release(handle, HandleKind::Texture, &res)) {
          const auto found = m_depthTargets.find(handle);
          if (found != m_depthTargets.end()) {
            DestroyDepthTarget(&found->second);
            m_depthTargets.erase(found);
          }
          if (!res.swapchain) {
            if (res.view != VK_NULL_HANDLE) vkDestroyImageView(m_device, res.view, nullptr);
            if (res.image != VK_NULL_HANDLE) vkDestroyImage(m_device, res.image, nullptr);
            if (res.memory != VK_NULL_HANDLE) vkFreeMemory(m_device, res.memory, nullptr);
          }
        }
        break;
      }
      case HandleKind::Sampler: {
        SamplerRes res;
        if (m_samplers.Release(handle, HandleKind::Sampler, &res) && res.sampler != VK_NULL_HANDLE) {
          vkDestroySampler(m_device, res.sampler, nullptr);
        }
        break;
      }
      case HandleKind::Shader: {
        ShaderRes res;
        if (m_shaders.Release(handle, HandleKind::Shader, &res) && res.module != VK_NULL_HANDLE) {
          vkDestroyShaderModule(m_device, res.module, nullptr);
        }
        break;
      }
      case HandleKind::Pipeline: {
        PipelineRes res;
        if (m_pipelines.Release(handle, HandleKind::Pipeline, &res)) {
          for (const PipelineVariant& variant : res.variants) {
            if (variant.pipeline != VK_NULL_HANDLE) vkDestroyPipeline(m_device, variant.pipeline, nullptr);
          }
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
    m_boundVariant = VK_NULL_HANDLE;
    m_boundVertexBuffer = kInvalidHandle;
    m_currentTexture = kInvalidHandle;
    m_currentSampler = kInvalidHandle;
    m_currentSet = VK_NULL_HANDLE;
    m_currentSetSlot = kInvalidFrameUboSlot;
    // 帧常量槽位每帧归零：一帧内的多次上传各自占一个槽，提交时都保持有效。
    m_frameUboUploads = 0;
    m_frameUboSlot = 0;
    m_frameUboInfo = m_frameUboInfos[0];

    m_hasAcquired = false;
    AcquireImage();
    vkResetDescriptorPool(m_device, m_descriptorPool, 0);
    vkResetCommandBuffer(m_command, 0);
    m_passIndexInFrame = 0;
    m_passCount = 0;
    m_lastPassBackbuffer = false;
    VkCommandBufferBeginInfo begin{};
    begin.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
    begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    vkBeginCommandBuffer(m_command, &begin);
    if (m_timestampSupported) {
      vkCmdResetQueryPool(m_command, m_timestampPool, 0, kTimestampQueryCount);
      vkCmdWriteTimestamp(m_command, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, m_timestampPool, 0);
    }
    m_frameRecording = true;
    m_frameSubmitted = false;
    return m_commandHandle;
  }

  void BeginRenderPass(Handle cmd, const RenderPassDesc& desc) override {
    (void)cmd;
    ++m_stats.passes;
    if (!m_hasAcquired) return;

    VkImage colorImage = VK_NULL_HANDLE;
    VkImageView colorView = VK_NULL_HANDLE;
    VkFormat colorFormat = VK_FORMAT_UNDEFINED;
    Extent2D extent{};
    VkImageLayout colorLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    VkImageLayout* colorLayoutSlot = nullptr;
    const bool isBackbuffer = desc.colorTarget == kInvalidHandle || desc.colorTarget == m_backBuffer;
    if (isBackbuffer) {
      colorImage = m_swapchainImages[m_acquiredImage];
      colorView = m_swapchainViews[m_acquiredImage];
      colorFormat = m_swapchainFormat;
      extent = m_swapchainExtent;
      colorLayout = m_swapchainLayouts[m_acquiredImage];
      colorLayoutSlot = &m_swapchainLayouts[m_acquiredImage];
    } else {
      TextureRes* texture = m_textures.Get(desc.colorTarget, HandleKind::Texture);
      if (texture == nullptr) {
        std::fprintf(stderr, "stratum/vk: BeginRenderPass 收到无效 colorTarget 0x%llX\n",
                     static_cast<unsigned long long>(desc.colorTarget));
        return;
      }
      colorImage = texture->image;
      colorView = texture->view;
      colorFormat = texture->format;
      extent = texture->size;
      colorLayout = texture->layout;
      colorLayoutSlot = &texture->layout;
    }
    if (extent.width == 0 || extent.height == 0) return;

    if (colorLayout != VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL) {
      TransitionImage(m_command, colorImage, VK_IMAGE_ASPECT_COLOR_BIT, colorLayout,
                      VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
      *colorLayoutSlot = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    }

    DepthTarget* depthTarget = nullptr;
    VkFormat depthFormat = VK_FORMAT_UNDEFINED;
    if (desc.depthEnabled) {
      if (isBackbuffer) {
        depthTarget = &m_swapchainDepth;
      } else {
        depthTarget = &m_depthTargets[desc.colorTarget];
      }
      if (depthTarget->image == VK_NULL_HANDLE) CreateDepthTarget(extent, depthTarget);
      if (depthTarget->image == VK_NULL_HANDLE) return;
      if (depthTarget->layout != VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL) {
        TransitionImage(m_command, depthTarget->image, VK_IMAGE_ASPECT_DEPTH_BIT, depthTarget->layout,
                        VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL);
        depthTarget->layout = VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL;
      }
      depthFormat = depthTarget->format;
    }

    // pass 之间唯一的同步点：前一 pass 的颜色/深度写入对后续采样可见。
    const PassLabel passLabel = ClassifyPass(isBackbuffer, desc.depthEnabled);
    if (m_timestampSupported && m_passIndexInFrame < kMaxPassTimestamps) {
      m_passLabels[m_passIndexInFrame] = passLabel;
      vkCmdWriteTimestamp(m_command, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, m_timestampPool,
                          kTimestampBase + m_passIndexInFrame * 2);
    }
    MemoryBarrier(m_command);

    VkRenderingAttachmentInfo colorAttachment{};
    colorAttachment.sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO;
    colorAttachment.imageView = colorView;
    colorAttachment.imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    colorAttachment.loadOp = desc.clearColor ? VK_ATTACHMENT_LOAD_OP_CLEAR : VK_ATTACHMENT_LOAD_OP_LOAD;
    colorAttachment.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
    colorAttachment.clearValue.color.float32[0] = desc.clearColorValue[0];
    colorAttachment.clearValue.color.float32[1] = desc.clearColorValue[1];
    colorAttachment.clearValue.color.float32[2] = desc.clearColorValue[2];
    colorAttachment.clearValue.color.float32[3] = desc.clearColorValue[3];

    VkRenderingAttachmentInfo depthAttachment{};
    depthAttachment.sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO;
    if (depthTarget != nullptr) {
      depthAttachment.imageView = depthTarget->view;
      depthAttachment.imageLayout = VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL;
      depthAttachment.loadOp = desc.clearDepth ? VK_ATTACHMENT_LOAD_OP_CLEAR : VK_ATTACHMENT_LOAD_OP_LOAD;
      depthAttachment.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
      depthAttachment.clearValue.depthStencil = {desc.clearDepthValue, 0};
    }

    VkRenderingInfo rendering{};
    rendering.sType = VK_STRUCTURE_TYPE_RENDERING_INFO;
    rendering.renderArea = {{0, 0}, {extent.width, extent.height}};
    rendering.layerCount = 1;
    rendering.colorAttachmentCount = 1;
    rendering.pColorAttachments = &colorAttachment;
    rendering.pDepthAttachment = depthTarget != nullptr ? &depthAttachment : nullptr;
    vkCmdBeginRendering(m_command, &rendering);
    m_inPass = true;
    m_passColorTarget = isBackbuffer ? kInvalidHandle : desc.colorTarget;
    m_passExtent = extent;
    m_passColorFormat = colorFormat;
    m_passDepthFormat = depthFormat;

    // 视口由上层 SetViewport 显式设置；这里只应用最近一次请求（分屏需要左右半屏）。
    ApplyViewport();
    const VkRect2D scissor{{0, 0}, {extent.width, extent.height}};
    vkCmdSetScissor(m_command, 0, 1, &scissor);
  }

  void SetViewport(Handle cmd, const Viewport& viewport) override {
    (void)cmd;
    m_viewportGl = viewport;
    if (!m_inPass) return;  // 延迟到 BeginRenderPass：需要目标高度做 y 翻转
    ApplyViewport();
  }

  void ApplyViewport() {
    if (m_viewportGl.width <= 0.0f || m_viewportGl.height <= 0.0f) return;
    // GL 视口原点在左下；VK 在左上。负高度保持 NDC +y 朝屏幕上方。
    VkViewport converted{};
    converted.x = m_viewportGl.x;
    converted.y = static_cast<float>(m_passExtent.height) - m_viewportGl.y;
    converted.width = m_viewportGl.width;
    converted.height = -m_viewportGl.height;
    converted.minDepth = m_viewportGl.minDepth;
    converted.maxDepth = m_viewportGl.maxDepth;
    vkCmdSetViewport(m_command, 0, 1, &converted);
  }

  void SetFrameConstants(Handle cmd, const void* data, std::uint32_t bytes) override {
    (void)cmd;
    if (data == nullptr || bytes == 0 || m_frameUboMapped == nullptr) return;
    if (m_frameUboUploads >= kFrameUboSlotCount) {
      std::fprintf(stderr, "stratum/vk: 帧常量槽位耗尽（%u）\n", kFrameUboSlotCount);
      return;
    }
    const std::uint32_t limit = static_cast<std::uint32_t>(sizeof(FrameConstants));
    const std::uint32_t copyBytes = bytes < limit ? bytes : limit;
    const std::uint32_t slot = m_frameUboUploads++;
    auto* base = static_cast<std::uint8_t*>(m_frameUboMapped);
    std::memcpy(base + static_cast<std::size_t>(slot) * kFrameUboSlotStride, data, copyBytes);
    m_frameUboSlot = slot;
    m_frameUboInfo = m_frameUboInfos[slot];
  }

  void SetPushConstants(Handle cmd, const void* data, std::uint32_t bytes) override {
    (void)cmd;
    if (data == nullptr || bytes == 0 || !m_inPass) return;
    const std::uint32_t limit = static_cast<std::uint32_t>(sizeof(PushConstants));
    const std::uint32_t copyBytes = bytes < limit ? bytes : limit;
    vkCmdPushConstants(m_command, m_pipelineLayout, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT,
                       0, copyBytes, data);
  }

  void BindPipeline(Handle cmd, Handle pipeline) override {
    (void)cmd;
    PipelineRes* res = m_pipelines.Get(pipeline, HandleKind::Pipeline);
    if (res == nullptr || !m_inPass) {
      std::fprintf(stderr, "stratum/vk: BindPipeline 收到无效句柄 0x%llX\n",
                   static_cast<unsigned long long>(pipeline));
      return;
    }
    const VkPipeline variant = GetOrCreateVariant(res, m_passColorFormat, m_passDepthFormat);
    if (variant == VK_NULL_HANDLE) return;
    if (pipeline != m_boundPipeline) ++m_stats.pipelineSwitches;
    m_boundPipeline = pipeline;
    if (variant != m_boundVariant) {
      vkCmdBindPipeline(m_command, VK_PIPELINE_BIND_POINT_GRAPHICS, variant);
      m_boundVariant = variant;
    }
  }

  void BindVertexBuffer(Handle cmd, Handle buffer) override {
    (void)cmd;
    BufferRes* res = m_buffers.Get(buffer, HandleKind::Buffer);
    if (res == nullptr || !m_inPass) return;
    m_boundVertexBuffer = buffer;
    const VkDeviceSize offset = 0;
    vkCmdBindVertexBuffers(m_command, 0, 1, &res->buffer, &offset);
  }

  void BindTexture(Handle cmd, Handle texture, Handle sampler) override {
    (void)cmd;
    m_currentTexture = texture;
    m_currentSampler = sampler;
    m_currentSet = VK_NULL_HANDLE;
    m_currentSetSlot = kInvalidFrameUboSlot;
  }

  void DrawIndexed(Handle cmd, const DrawIndexedDesc& desc) override {
    (void)cmd;
    if (!m_inPass || m_boundPipeline == kInvalidHandle || m_boundVertexBuffer == kInvalidHandle) {
      std::fprintf(stderr, "stratum/vk: DrawIndexed 状态不完整（pipeline/vb/pass）\n");
      return;
    }
    BufferRes* index = m_buffers.Get(desc.indexBuffer, HandleKind::Buffer);
    if (index == nullptr) {
      std::fprintf(stderr, "stratum/vk: DrawIndexed 缺少索引缓冲\n");
      return;
    }
    if (m_currentSet == VK_NULL_HANDLE || m_currentSetSlot != m_frameUboSlot) {
      m_currentSet = AllocateDrawDescriptor(m_currentTexture, m_currentSampler);
      if (m_currentSet == VK_NULL_HANDLE) return;
      m_currentSetSlot = m_frameUboSlot;
      vkCmdBindDescriptorSets(m_command, VK_PIPELINE_BIND_POINT_GRAPHICS, m_pipelineLayout, 0, 1,
                              &m_currentSet, 0, nullptr);
    }
    vkCmdBindIndexBuffer(m_command, index->buffer, desc.firstIndex * sizeof(std::uint32_t),
                         VK_INDEX_TYPE_UINT32);
    vkCmdDrawIndexed(m_command, static_cast<std::uint32_t>(desc.indexCount), 1, 0,
                     static_cast<std::uint32_t>(desc.vertexOffset), 0);
    ++m_stats.draws;
    m_stats.vertices += desc.indexCount;
  }

  void EndRenderPass(Handle cmd) override {
    (void)cmd;
    if (!m_inPass) return;
    vkCmdEndRendering(m_command);
    m_inPass = false;
    if (m_timestampSupported && m_passIndexInFrame < kMaxPassTimestamps) {
      vkCmdWriteTimestamp(m_command, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, m_timestampPool,
                          kTimestampBase + m_passIndexInFrame * 2 + 1);
      ++m_passIndexInFrame;
      m_passCount = m_passIndexInFrame;
    }
    // 离屏颜色目标回到 GENERAL：下一个 pass 可能把它当纹理采样。
    if (m_passColorTarget != kInvalidHandle && m_passColorTarget != m_backBuffer) {
      TextureRes* texture = m_textures.Get(m_passColorTarget, HandleKind::Texture);
      if (texture != nullptr) {
        TransitionImage(m_command, texture->image, VK_IMAGE_ASPECT_COLOR_BIT,
                        VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_GENERAL);
        texture->layout = VK_IMAGE_LAYOUT_GENERAL;
      }
    }
    m_passColorTarget = kInvalidHandle;
  }

  void EndFrame(Handle cmd) override {
    (void)cmd;
    if (!m_frameSubmitted) SubmitFrame();
    PresentFrame();
  }

  void WaitIdle() override {
    if (m_device != VK_NULL_HANDLE) vkDeviceWaitIdle(m_device);
  }

  void ResizeSwapchain(Extent2D size) override {
    if (size.width == 0 || size.height == 0) return;  // 最小化：保留旧交换链
    if (size.width == m_extent.width && size.height == m_extent.height && m_swapchain != VK_NULL_HANDLE) return;
    m_extent = size;
    RecreateSwapchain();
  }

  bool ReadBackBuffer(std::vector<std::uint8_t>& rgba, Extent2D& size) override {
    if (m_swapchain == VK_NULL_HANDLE || m_readbackBuffer == VK_NULL_HANDLE || !m_hasAcquired) return false;
    if (!m_swapchainCanTransfer) return false;
    if (!m_frameSubmitted) SubmitFrame();

    VkCommandBuffer copy = BeginSingleTime();
    if (copy == VK_NULL_HANDLE) return false;
    const VkImage image = m_swapchainImages[m_acquiredImage];
    TransitionImage(copy, image, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_PRESENT_SRC_KHR,
                    VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
    VkBufferImageCopy region{};
    region.bufferOffset = 0;
    region.bufferRowLength = 0;
    region.bufferImageHeight = 0;
    region.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    region.imageOffset = {0, 0, 0};
    region.imageExtent = {m_swapchainExtent.width, m_swapchainExtent.height, 1};
    vkCmdCopyImageToBuffer(copy, image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, m_readbackBuffer, 1, &region);
    TransitionImage(copy, image, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                    VK_IMAGE_LAYOUT_PRESENT_SRC_KHR);
    EndSingleTime(copy);
    m_swapchainLayouts[m_acquiredImage] = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;

    const std::uint32_t width = m_swapchainExtent.width;
    const std::uint32_t height = m_swapchainExtent.height;
    rgba.resize(static_cast<std::size_t>(width) * height * 4u);
    const auto* source = static_cast<const std::uint8_t*>(m_readbackMapped);
    if (source == nullptr) return false;
    const bool bgra = m_swapchainFormat == VK_FORMAT_B8G8R8A8_UNORM ||
                      m_swapchainFormat == VK_FORMAT_B8G8R8A8_SRGB;
    // IRHI 契约：行优先、自下而上。VK 图像第 0 行是顶行，这里做垂直翻转。
    for (std::uint32_t y = 0; y < height; ++y) {
      const std::uint8_t* row = source + static_cast<std::size_t>(height - 1 - y) * width * 4u;
      std::uint8_t* dst = rgba.data() + static_cast<std::size_t>(y) * width * 4u;
      if (bgra) {
        for (std::uint32_t x = 0; x < width; ++x) {
          dst[x * 4u + 0] = row[x * 4u + 2];
          dst[x * 4u + 1] = row[x * 4u + 1];
          dst[x * 4u + 2] = row[x * 4u + 0];
          dst[x * 4u + 3] = row[x * 4u + 3];
        }
      } else {
        std::memcpy(dst, row, static_cast<std::size_t>(width) * 4u);
      }
    }
    size = m_swapchainExtent;
    return true;
  }

 private:
  void DestroyDebugMessenger() {
    if (m_debugMessenger != VK_NULL_HANDLE) {
      const auto destroyMessenger = reinterpret_cast<PFN_vkDestroyDebugUtilsMessengerEXT>(
          vkGetInstanceProcAddr(m_instance, "vkDestroyDebugUtilsMessengerEXT"));
      if (destroyMessenger != nullptr) destroyMessenger(m_instance, m_debugMessenger, nullptr);
      m_debugMessenger = VK_NULL_HANDLE;
    }
  }

  bool CreateInstance() {
    VkApplicationInfo application{};
    application.sType = VK_STRUCTURE_TYPE_APPLICATION_INFO;
    application.pApplicationName = "stratum-engine";
    application.applicationVersion = VK_MAKE_VERSION(0, 2, 0);
    application.pEngineName = "stratum";
    application.engineVersion = VK_MAKE_VERSION(0, 2, 0);
    application.apiVersion = VK_API_VERSION_1_3;

    std::uint32_t extensionCount = 0;
    const char** glfwExtensions = glfwGetRequiredInstanceExtensions(&extensionCount);
    if (glfwExtensions == nullptr || extensionCount == 0) {
      std::fprintf(stderr, "stratum/vk: GLFW 未提供 Vulkan 实例扩展\n");
      return false;
    }
    std::vector<const char*> extensions(glfwExtensions, glfwExtensions + extensionCount);
    std::vector<const char*> layers;
    VkDebugUtilsMessengerCreateInfoEXT debugCreate{};
    m_validationEnabled = EnvFlag("STRATUM_VK_VALIDATION") &&
                          InstanceLayerAvailable("VK_LAYER_KHRONOS_validation") &&
                          InstanceExtensionAvailable(VK_EXT_DEBUG_UTILS_EXTENSION_NAME);
    if (m_validationEnabled) {
      layers.push_back("VK_LAYER_KHRONOS_validation");
      extensions.push_back(VK_EXT_DEBUG_UTILS_EXTENSION_NAME);
      debugCreate.sType = VK_STRUCTURE_TYPE_DEBUG_UTILS_MESSENGER_CREATE_INFO_EXT;
      debugCreate.messageSeverity =
          VK_DEBUG_UTILS_MESSAGE_SEVERITY_WARNING_BIT_EXT | VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT;
      debugCreate.messageType = VK_DEBUG_UTILS_MESSAGE_TYPE_GENERAL_BIT_EXT |
                                VK_DEBUG_UTILS_MESSAGE_TYPE_VALIDATION_BIT_EXT |
                                VK_DEBUG_UTILS_MESSAGE_TYPE_PERFORMANCE_BIT_EXT;
      debugCreate.pfnUserCallback = DebugCallback;
      std::printf("stratum/vk: validation layer enabled\n");
    }
    VkInstanceCreateInfo info{};
    info.sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO;
    info.pNext = m_validationEnabled ? &debugCreate : nullptr;
    info.pApplicationInfo = &application;
    info.enabledLayerCount = static_cast<std::uint32_t>(layers.size());
    info.ppEnabledLayerNames = layers.data();
    info.enabledExtensionCount = static_cast<std::uint32_t>(extensions.size());
    info.ppEnabledExtensionNames = extensions.data();
    if (vkCreateInstance(&info, nullptr, &m_instance) != VK_SUCCESS) {
      std::fprintf(stderr, "stratum/vk: vkCreateInstance 失败\n");
      return false;
    }
    if (m_validationEnabled) {
      const auto createMessenger = reinterpret_cast<PFN_vkCreateDebugUtilsMessengerEXT>(
          vkGetInstanceProcAddr(m_instance, "vkCreateDebugUtilsMessengerEXT"));
      if (createMessenger != nullptr) {
        createMessenger(m_instance, &debugCreate, nullptr, &m_debugMessenger);
      }
    }
    if (glfwCreateWindowSurface(m_instance, m_window, nullptr, &m_surface) != VK_SUCCESS) {
      std::fprintf(stderr, "stratum/vk: glfwCreateWindowSurface 失败\n");
      return false;
    }
    return true;
  }

  bool PickPhysicalDevice() {
    std::uint32_t count = 0;
    if (vkEnumeratePhysicalDevices(m_instance, &count, nullptr) != VK_SUCCESS || count == 0) {
      std::fprintf(stderr, "stratum/vk: 没有可用物理设备\n");
      return false;
    }
    std::vector<VkPhysicalDevice> devices(count);
    vkEnumeratePhysicalDevices(m_instance, &count, devices.data());

    int bestScore = -1000000;
    for (const VkPhysicalDevice device : devices) {
      VkPhysicalDeviceProperties properties{};
      vkGetPhysicalDeviceProperties(device, &properties);
      if (properties.apiVersion < VK_API_VERSION_1_3) continue;

      VkPhysicalDeviceVulkan13Features features13{};
      features13.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES;
      VkPhysicalDeviceFeatures2 features{};
      features.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2;
      features.pNext = &features13;
      vkGetPhysicalDeviceFeatures2(device, &features);
      if (features13.dynamicRendering != VK_TRUE) continue;

      std::uint32_t familyCount = 0;
      vkGetPhysicalDeviceQueueFamilyProperties(device, &familyCount, nullptr);
      std::vector<VkQueueFamilyProperties> families(familyCount);
      vkGetPhysicalDeviceQueueFamilyProperties(device, &familyCount, families.data());
      std::uint32_t graphicsFamily = UINT32_MAX;
      std::uint32_t presentFamily = UINT32_MAX;
      for (std::uint32_t i = 0; i < familyCount; ++i) {
        if ((families[i].queueFlags & VK_QUEUE_GRAPHICS_BIT) != 0 && graphicsFamily == UINT32_MAX) {
          graphicsFamily = i;
        }
        VkBool32 presentSupport = VK_FALSE;
        vkGetPhysicalDeviceSurfaceSupportKHR(device, i, m_surface, &presentSupport);
        if (presentSupport == VK_TRUE && presentFamily == UINT32_MAX) presentFamily = i;
      }
      if (graphicsFamily == UINT32_MAX || presentFamily == UINT32_MAX) continue;
      if (graphicsFamily != presentFamily) continue;  // 简化：单队列族

      int score = 10;
      if (properties.deviceType == VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU) score += 300;
      if (properties.deviceType == VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU) score += 200;
      if (properties.deviceType == VK_PHYSICAL_DEVICE_TYPE_CPU) score -= 100;
      if (std::strstr(properties.deviceName, "Dozen") != nullptr) score -= 500;  // 优先原生驱动
      if (score > bestScore) {
        bestScore = score;
        m_physical = device;
        m_queueFamily = graphicsFamily;
      }
    }
    if (m_physical == VK_NULL_HANDLE) {
      std::fprintf(stderr, "stratum/vk: 没有满足 Vulkan 1.3 + 动态渲染 + 单队列族的设备\n");
      return false;
    }
    return true;
  }

  bool CreateDevice() {
    const float priority = 1.0f;
    VkDeviceQueueCreateInfo queueInfo{};
    queueInfo.sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO;
    queueInfo.queueFamilyIndex = m_queueFamily;
    queueInfo.queueCount = 1;
    queueInfo.pQueuePriorities = &priority;

    VkPhysicalDeviceVulkan13Features features13{};
    features13.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES;
    features13.dynamicRendering = VK_TRUE;

    VkPhysicalDeviceFeatures2 features{};
    features.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2;
    features.pNext = &features13;

    const char* extensions[] = {VK_KHR_SWAPCHAIN_EXTENSION_NAME};
    VkDeviceCreateInfo info{};
    info.sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO;
    info.pNext = &features;
    info.queueCreateInfoCount = 1;
    info.pQueueCreateInfos = &queueInfo;
    info.enabledExtensionCount = 1;
    info.ppEnabledExtensionNames = extensions;
    if (vkCreateDevice(m_physical, &info, nullptr, &m_device) != VK_SUCCESS) {
      std::fprintf(stderr, "stratum/vk: vkCreateDevice 失败\n");
      return false;
    }
    vkGetDeviceQueue(m_device, m_queueFamily, 0, &m_queue);
    return true;
  }

  bool CreateCommandResources() {
    VkCommandPoolCreateInfo poolInfo{};
    poolInfo.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO;
    poolInfo.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
    poolInfo.queueFamilyIndex = m_queueFamily;
    if (vkCreateCommandPool(m_device, &poolInfo, nullptr, &m_commandPool) != VK_SUCCESS) return false;

    VkCommandBufferAllocateInfo allocate{};
    allocate.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
    allocate.commandPool = m_commandPool;
    allocate.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    allocate.commandBufferCount = 1;
    if (vkAllocateCommandBuffers(m_device, &allocate, &m_command) != VK_SUCCESS) return false;

    VkSemaphoreCreateInfo semaphoreInfo{};
    semaphoreInfo.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO;
    VkFenceCreateInfo fenceInfo{};
    fenceInfo.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO;
    if (vkCreateSemaphore(m_device, &semaphoreInfo, nullptr, &m_imageAvailable) != VK_SUCCESS ||
        vkCreateFence(m_device, &fenceInfo, nullptr, &m_inFlight) != VK_SUCCESS) {
      return false;
    }
    m_commandHandle = m_commands.Create(HandleKind::CommandBuffer, CmdRes{});
    return true;
  }

  bool CreateDescriptors() {
    VkDescriptorSetLayoutBinding bindings[2]{};
    bindings[0].binding = 0;
    bindings[0].descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
    bindings[0].descriptorCount = 1;
    bindings[0].stageFlags = VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT;
    bindings[1].binding = 2;
    bindings[1].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    bindings[1].descriptorCount = 1;
    bindings[1].stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;

    VkDescriptorSetLayoutCreateInfo layoutInfo{};
    layoutInfo.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
    layoutInfo.bindingCount = 2;
    layoutInfo.pBindings = bindings;
    if (vkCreateDescriptorSetLayout(m_device, &layoutInfo, nullptr, &m_setLayout) != VK_SUCCESS) return false;

    VkPushConstantRange pushRange{};
    pushRange.stageFlags = VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT;
    pushRange.offset = 0;
    pushRange.size = static_cast<std::uint32_t>(sizeof(PushConstants));
    VkPipelineLayoutCreateInfo pipelineInfo{};
    pipelineInfo.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
    pipelineInfo.setLayoutCount = 1;
    pipelineInfo.pSetLayouts = &m_setLayout;
    pipelineInfo.pushConstantRangeCount = 1;
    pipelineInfo.pPushConstantRanges = &pushRange;
    if (vkCreatePipelineLayout(m_device, &pipelineInfo, nullptr, &m_pipelineLayout) != VK_SUCCESS) return false;

    VkDescriptorPoolSize sizes[2]{};
    sizes[0].type = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
    sizes[0].descriptorCount = 8192;
    sizes[1].type = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    sizes[1].descriptorCount = 8192;
    VkDescriptorPoolCreateInfo poolInfo{};
    poolInfo.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO;
    poolInfo.maxSets = 8192;
    poolInfo.poolSizeCount = 2;
    poolInfo.pPoolSizes = sizes;
    if (vkCreateDescriptorPool(m_device, &poolInfo, nullptr, &m_descriptorPool) != VK_SUCCESS) return false;

    VkBufferCreateInfo bufferInfo{};
    bufferInfo.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
    bufferInfo.size = static_cast<VkDeviceSize>(kFrameUboSlotCount) * kFrameUboSlotStride;
    bufferInfo.usage = VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT;
    bufferInfo.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    if (vkCreateBuffer(m_device, &bufferInfo, nullptr, &m_frameUbo) != VK_SUCCESS) return false;
    VkMemoryRequirements requirements{};
    vkGetBufferMemoryRequirements(m_device, m_frameUbo, &requirements);
    const std::uint32_t memoryType = FindMemoryType(
        requirements.memoryTypeBits,
        VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
    if (memoryType == UINT32_MAX) return false;
    VkMemoryAllocateInfo allocate{};
    allocate.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
    allocate.allocationSize = requirements.size;
    allocate.memoryTypeIndex = memoryType;
    if (vkAllocateMemory(m_device, &allocate, nullptr, &m_frameUboMemory) != VK_SUCCESS) return false;
    if (vkBindBufferMemory(m_device, m_frameUbo, m_frameUboMemory, 0) != VK_SUCCESS) return false;
    if (vkMapMemory(m_device, m_frameUboMemory, 0, VK_WHOLE_SIZE, 0, &m_frameUboMapped) != VK_SUCCESS) return false;
    std::memset(m_frameUboMapped, 0, static_cast<std::size_t>(kFrameUboSlotCount) * kFrameUboSlotStride);
    for (std::uint32_t slot = 0; slot < kFrameUboSlotCount; ++slot) {
      m_frameUboInfos[slot].buffer = m_frameUbo;
      m_frameUboInfos[slot].offset = static_cast<VkDeviceSize>(slot) * kFrameUboSlotStride;
      m_frameUboInfos[slot].range = sizeof(FrameConstants);
    }
    m_frameUboInfo = m_frameUboInfos[0];
    return true;
  }

  bool CreateSwapchain() {
    VkSurfaceCapabilitiesKHR capabilities{};
    if (vkGetPhysicalDeviceSurfaceCapabilitiesKHR(m_physical, m_surface, &capabilities) != VK_SUCCESS) return false;

    std::uint32_t formatCount = 0;
    vkGetPhysicalDeviceSurfaceFormatsKHR(m_physical, m_surface, &formatCount, nullptr);
    if (formatCount == 0) return false;
    std::vector<VkSurfaceFormatKHR> formats(formatCount);
    vkGetPhysicalDeviceSurfaceFormatsKHR(m_physical, m_surface, &formatCount, formats.data());

    std::uint32_t modeCount = 0;
    vkGetPhysicalDeviceSurfacePresentModesKHR(m_physical, m_surface, &modeCount, nullptr);
    std::vector<VkPresentModeKHR> modes(modeCount);
    if (modeCount > 0) vkGetPhysicalDeviceSurfacePresentModesKHR(m_physical, m_surface, &modeCount, modes.data());

    VkSurfaceFormatKHR surfaceFormat = formats[0];
    if (surfaceFormat.format == VK_FORMAT_UNDEFINED) {
      surfaceFormat.format = VK_FORMAT_B8G8R8A8_UNORM;
      surfaceFormat.colorSpace = VK_COLOR_SPACE_SRGB_NONLINEAR_KHR;
    } else {
      bool found = false;
      const VkFormat preferred[2] = {VK_FORMAT_B8G8R8A8_UNORM, VK_FORMAT_R8G8B8A8_UNORM};
      for (const VkFormat format : preferred) {
        for (const VkSurfaceFormatKHR& candidate : formats) {
          if (candidate.format == format && candidate.colorSpace == VK_COLOR_SPACE_SRGB_NONLINEAR_KHR) {
            surfaceFormat = candidate;
            found = true;
            break;
          }
        }
        if (found) break;
      }
    }

    Extent2D extent{};
    if (capabilities.currentExtent.width != UINT32_MAX) {
      extent = {capabilities.currentExtent.width, capabilities.currentExtent.height};
    } else {
      extent.width = std::max(capabilities.minImageExtent.width,
                              std::min(capabilities.maxImageExtent.width, m_extent.width));
      extent.height = std::max(capabilities.minImageExtent.height,
                               std::min(capabilities.maxImageExtent.height, m_extent.height));
    }
    if (extent.width == 0 || extent.height == 0) return false;

    VkPresentModeKHR presentMode = VK_PRESENT_MODE_FIFO_KHR;
    if (!m_vsync) {
      for (const VkPresentModeKHR mode : modes) {
        if (mode == VK_PRESENT_MODE_IMMEDIATE_KHR) {
          presentMode = mode;
          break;
        }
        if (mode == VK_PRESENT_MODE_MAILBOX_KHR) presentMode = mode;
      }
    }

    std::uint32_t imageCount = capabilities.minImageCount + 1;
    if (capabilities.maxImageCount > 0 && imageCount > capabilities.maxImageCount) {
      imageCount = capabilities.maxImageCount;
    }

    VkSwapchainCreateInfoKHR info{};
    info.sType = VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR;
    info.surface = m_surface;
    info.minImageCount = imageCount;
    info.imageFormat = surfaceFormat.format;
    info.imageColorSpace = surfaceFormat.colorSpace;
    info.imageExtent = {extent.width, extent.height};
    info.imageArrayLayers = 1;
    m_swapchainCanTransfer = (capabilities.supportedUsageFlags & VK_IMAGE_USAGE_TRANSFER_SRC_BIT) != 0;
    info.imageUsage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
    if (m_swapchainCanTransfer) info.imageUsage |= VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
    info.imageSharingMode = VK_SHARING_MODE_EXCLUSIVE;
    info.preTransform = capabilities.currentTransform;
    info.compositeAlpha = VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR;
    info.presentMode = presentMode;
    info.clipped = VK_TRUE;
    info.oldSwapchain = VK_NULL_HANDLE;
    if (vkCreateSwapchainKHR(m_device, &info, nullptr, &m_swapchain) != VK_SUCCESS) {
      std::fprintf(stderr, "stratum/vk: vkCreateSwapchainKHR 失败\n");
      return false;
    }

    std::uint32_t swapchainImageCount = 0;
    vkGetSwapchainImagesKHR(m_device, m_swapchain, &swapchainImageCount, nullptr);
    m_swapchainImages.resize(swapchainImageCount);
    vkGetSwapchainImagesKHR(m_device, m_swapchain, &swapchainImageCount, m_swapchainImages.data());
    m_swapchainViews.resize(swapchainImageCount, VK_NULL_HANDLE);
    for (std::uint32_t i = 0; i < swapchainImageCount; ++i) {
      m_swapchainViews[i] = CreateImageView(m_swapchainImages[i], surfaceFormat.format, false);
      if (m_swapchainViews[i] == VK_NULL_HANDLE) return false;
    }
    m_swapchainFormat = surfaceFormat.format;
    m_swapchainExtent = extent;
    m_extent = extent;
    m_swapchainLayouts.assign(swapchainImageCount, VK_IMAGE_LAYOUT_UNDEFINED);
    CreateDepthTarget(extent, &m_swapchainDepth);
    CreateReadbackBuffer(extent);

    if (m_backBuffer == kInvalidHandle) {
      TextureRes backBuffer;
      backBuffer.size = extent;
      backBuffer.format = surfaceFormat.format;
      backBuffer.swapchain = true;
      m_backBuffer = m_textures.Create(HandleKind::Texture, backBuffer);
    } else {
      TextureRes* backBuffer = m_textures.Get(m_backBuffer, HandleKind::Texture);
      if (backBuffer != nullptr) {
        backBuffer->size = extent;
        backBuffer->format = surfaceFormat.format;
      }
    }
    return true;
  }

  void DestroySwapchainResources() {
    if (m_device == VK_NULL_HANDLE) return;
    for (VkImageView& view : m_swapchainViews) {
      if (view != VK_NULL_HANDLE) vkDestroyImageView(m_device, view, nullptr);
      view = VK_NULL_HANDLE;
    }
    m_swapchainViews.clear();
    m_swapchainImages.clear();
    m_swapchainLayouts.clear();
    DestroyDepthTarget(&m_swapchainDepth);
    if (m_readbackMapped != nullptr) {
      vkUnmapMemory(m_device, m_readbackMemory);
      m_readbackMapped = nullptr;
    }
    if (m_readbackBuffer != VK_NULL_HANDLE) {
      vkDestroyBuffer(m_device, m_readbackBuffer, nullptr);
      m_readbackBuffer = VK_NULL_HANDLE;
    }
    if (m_readbackMemory != VK_NULL_HANDLE) {
      vkFreeMemory(m_device, m_readbackMemory, nullptr);
      m_readbackMemory = VK_NULL_HANDLE;
    }
    if (m_swapchain != VK_NULL_HANDLE) {
      vkDestroySwapchainKHR(m_device, m_swapchain, nullptr);
      m_swapchain = VK_NULL_HANDLE;
    }
  }

  void RecreateSwapchain() {
    if (m_device == VK_NULL_HANDLE) return;
    vkDeviceWaitIdle(m_device);
    m_hasAcquired = false;
    m_frameRecording = false;
    m_frameSubmitted = true;
    DestroySwapchainResources();
    if (!CreateSwapchain()) {
      std::fprintf(stderr, "stratum/vk: 交换链重建失败\n");
    }
  }

  bool CreateReadbackBuffer(Extent2D extent) {
    const std::uint64_t size = static_cast<std::uint64_t>(extent.width) * extent.height * 4ull;
    if (size == 0) return false;
    VkBufferCreateInfo info{};
    info.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
    info.size = size;
    info.usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT;
    info.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    if (vkCreateBuffer(m_device, &info, nullptr, &m_readbackBuffer) != VK_SUCCESS) return false;
    VkMemoryRequirements requirements{};
    vkGetBufferMemoryRequirements(m_device, m_readbackBuffer, &requirements);
    const std::uint32_t memoryType = FindMemoryType(
        requirements.memoryTypeBits,
        VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
    if (memoryType == UINT32_MAX) return false;
    VkMemoryAllocateInfo allocate{};
    allocate.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
    allocate.allocationSize = requirements.size;
    allocate.memoryTypeIndex = memoryType;
    if (vkAllocateMemory(m_device, &allocate, nullptr, &m_readbackMemory) != VK_SUCCESS) return false;
    if (vkBindBufferMemory(m_device, m_readbackBuffer, m_readbackMemory, 0) != VK_SUCCESS) return false;
    if (vkMapMemory(m_device, m_readbackMemory, 0, VK_WHOLE_SIZE, 0, &m_readbackMapped) != VK_SUCCESS) return false;
    return true;
  }

  bool CreateDefaultResources() {
    const std::uint8_t white[4] = {255, 255, 255, 255};
    TextureDesc textureDesc;
    textureDesc.size = {1, 1};
    textureDesc.format = TextureFormat::RGBA8_UNorm;
    textureDesc.pixels = white;
    textureDesc.debugName = "vk.dummy";
    m_dummyTexture = CreateTexture(textureDesc);

    SamplerDesc samplerDesc;
    samplerDesc.linear = true;
    samplerDesc.repeat = false;
    m_dummySampler = CreateSampler(samplerDesc);
    return m_dummyTexture != kInvalidHandle && m_dummySampler != kInvalidHandle;
  }

  std::uint32_t FindMemoryType(std::uint32_t typeBits, VkMemoryPropertyFlags properties) const {
    VkPhysicalDeviceMemoryProperties memoryProperties{};
    vkGetPhysicalDeviceMemoryProperties(m_physical, &memoryProperties);
    for (std::uint32_t i = 0; i < memoryProperties.memoryTypeCount; ++i) {
      if ((typeBits & (1u << i)) != 0 &&
          (memoryProperties.memoryTypes[i].propertyFlags & properties) == properties) {
        return i;
      }
    }
    return UINT32_MAX;
  }

  VkImage CreateImage(VkFormat format, Extent2D extent, VkImageUsageFlags usage, VkDeviceMemory* memory) {
    VkImageCreateInfo info{};
    info.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
    info.imageType = VK_IMAGE_TYPE_2D;
    info.format = format;
    info.extent = {extent.width, extent.height, 1};
    info.mipLevels = 1;
    info.arrayLayers = 1;
    info.samples = VK_SAMPLE_COUNT_1_BIT;
    info.tiling = VK_IMAGE_TILING_OPTIMAL;
    info.usage = usage;
    info.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    info.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    VkImage image = VK_NULL_HANDLE;
    if (vkCreateImage(m_device, &info, nullptr, &image) != VK_SUCCESS) return VK_NULL_HANDLE;
    VkMemoryRequirements requirements{};
    vkGetImageMemoryRequirements(m_device, image, &requirements);
    const std::uint32_t memoryType = FindMemoryType(requirements.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
    if (memoryType == UINT32_MAX) {
      vkDestroyImage(m_device, image, nullptr);
      return VK_NULL_HANDLE;
    }
    VkMemoryAllocateInfo allocate{};
    allocate.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
    allocate.allocationSize = requirements.size;
    allocate.memoryTypeIndex = memoryType;
    *memory = VK_NULL_HANDLE;
    if (vkAllocateMemory(m_device, &allocate, nullptr, memory) != VK_SUCCESS ||
        vkBindImageMemory(m_device, image, *memory, 0) != VK_SUCCESS) {
      if (*memory != VK_NULL_HANDLE) vkFreeMemory(m_device, *memory, nullptr);
      *memory = VK_NULL_HANDLE;
      vkDestroyImage(m_device, image, nullptr);
      return VK_NULL_HANDLE;
    }
    return image;
  }

  VkImageView CreateImageView(VkImage image, VkFormat format, bool depth) {
    VkImageViewCreateInfo info{};
    info.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
    info.image = image;
    info.viewType = VK_IMAGE_VIEW_TYPE_2D;
    info.format = format;
    info.subresourceRange = {static_cast<VkImageAspectFlags>(depth ? VK_IMAGE_ASPECT_DEPTH_BIT
                                                                  : VK_IMAGE_ASPECT_COLOR_BIT),
                             0, 1, 0, 1};
    VkImageView view = VK_NULL_HANDLE;
    if (vkCreateImageView(m_device, &info, nullptr, &view) != VK_SUCCESS) return VK_NULL_HANDLE;
    return view;
  }

  VkFormat ChooseDepthFormat() const {
    const VkFormat candidates[3] = {VK_FORMAT_D32_SFLOAT, VK_FORMAT_D24_UNORM_S8_UINT, VK_FORMAT_D16_UNORM};
    for (const VkFormat format : candidates) {
      VkFormatProperties properties{};
      vkGetPhysicalDeviceFormatProperties(m_physical, format, &properties);
      if ((properties.optimalTilingFeatures & VK_FORMAT_FEATURE_DEPTH_STENCIL_ATTACHMENT_BIT) != 0) return format;
    }
    return VK_FORMAT_D32_SFLOAT;
  }

  void CreateDepthTarget(Extent2D extent, DepthTarget* target) {
    if (target->image != VK_NULL_HANDLE) return;
    target->format = ChooseDepthFormat();
    target->image = CreateImage(target->format, extent, VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT,
                                &target->memory);
    if (target->image == VK_NULL_HANDLE) return;
    target->view = CreateImageView(target->image, target->format, true);
    target->layout = VK_IMAGE_LAYOUT_UNDEFINED;
  }

  void DestroyDepthTarget(DepthTarget* target) {
    if (target == nullptr || m_device == VK_NULL_HANDLE) return;
    if (target->view != VK_NULL_HANDLE) vkDestroyImageView(m_device, target->view, nullptr);
    if (target->image != VK_NULL_HANDLE) vkDestroyImage(m_device, target->image, nullptr);
    if (target->memory != VK_NULL_HANDLE) vkFreeMemory(m_device, target->memory, nullptr);
    target->view = VK_NULL_HANDLE;
    target->image = VK_NULL_HANDLE;
    target->memory = VK_NULL_HANDLE;
    target->layout = VK_IMAGE_LAYOUT_UNDEFINED;
  }

  void UploadTexture(TextureRes* texture, const void* pixels) {
    const std::uint64_t size =
        static_cast<std::uint64_t>(texture->size.width) * texture->size.height * 4ull;
    VkBuffer staging = VK_NULL_HANDLE;
    VkDeviceMemory stagingMemory = VK_NULL_HANDLE;
    void* mapped = nullptr;
    VkBufferCreateInfo bufferInfo{};
    bufferInfo.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
    bufferInfo.size = size;
    bufferInfo.usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT;
    bufferInfo.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    if (vkCreateBuffer(m_device, &bufferInfo, nullptr, &staging) != VK_SUCCESS) return;
    VkMemoryRequirements requirements{};
    vkGetBufferMemoryRequirements(m_device, staging, &requirements);
    const std::uint32_t memoryType = FindMemoryType(
        requirements.memoryTypeBits,
        VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
    VkMemoryAllocateInfo allocate{};
    allocate.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
    allocate.allocationSize = requirements.size;
    allocate.memoryTypeIndex = memoryType;
    if (memoryType == UINT32_MAX || vkAllocateMemory(m_device, &allocate, nullptr, &stagingMemory) != VK_SUCCESS ||
        vkBindBufferMemory(m_device, staging, stagingMemory, 0) != VK_SUCCESS ||
        vkMapMemory(m_device, stagingMemory, 0, VK_WHOLE_SIZE, 0, &mapped) != VK_SUCCESS) {
      if (stagingMemory != VK_NULL_HANDLE) vkFreeMemory(m_device, stagingMemory, nullptr);
      vkDestroyBuffer(m_device, staging, nullptr);
      return;
    }
    std::memcpy(mapped, pixels, static_cast<std::size_t>(size));
    vkUnmapMemory(m_device, stagingMemory);

    VkCommandBuffer cmd = BeginSingleTime();
    if (cmd != VK_NULL_HANDLE) {
      TransitionImage(cmd, texture->image, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_UNDEFINED,
                      VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
      VkBufferImageCopy region{};
      region.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
      region.imageExtent = {texture->size.width, texture->size.height, 1};
      vkCmdCopyBufferToImage(cmd, staging, texture->image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region);
      TransitionImage(cmd, texture->image, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                      VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
      EndSingleTime(cmd);
    }
    vkDestroyBuffer(m_device, staging, nullptr);
    vkFreeMemory(m_device, stagingMemory, nullptr);
  }

  VkShaderModule CreateShaderModule(const std::vector<std::uint32_t>& words) {
    if (words.empty()) return VK_NULL_HANDLE;
    VkShaderModuleCreateInfo info{};
    info.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO;
    info.codeSize = words.size() * sizeof(std::uint32_t);
    info.pCode = words.data();
    VkShaderModule module = VK_NULL_HANDLE;
    if (vkCreateShaderModule(m_device, &info, nullptr, &module) != VK_SUCCESS) return VK_NULL_HANDLE;
    return module;
  }

  VkPipeline GetOrCreateVariant(PipelineRes* pipeline, VkFormat colorFormat, VkFormat depthFormat) {
    for (const PipelineVariant& variant : pipeline->variants) {
      if (variant.colorFormat == colorFormat && variant.depthFormat == depthFormat) return variant.pipeline;
    }
    VkPipeline created = BuildPipelineVariant(*pipeline, colorFormat, depthFormat);
    if (created != VK_NULL_HANDLE) {
      pipeline->variants.push_back(PipelineVariant{colorFormat, depthFormat, created});
    }
    return created;
  }

  VkPipeline BuildPipelineVariant(const PipelineRes& pipeline, VkFormat colorFormat, VkFormat depthFormat) {
    const VkShaderModule vs = CreateShaderModule(pipeline.vertexSpirv);
    const VkShaderModule fs = CreateShaderModule(pipeline.fragmentSpirv);
    if (vs == VK_NULL_HANDLE || fs == VK_NULL_HANDLE) {
      if (vs != VK_NULL_HANDLE) vkDestroyShaderModule(m_device, vs, nullptr);
      if (fs != VK_NULL_HANDLE) vkDestroyShaderModule(m_device, fs, nullptr);
      return VK_NULL_HANDLE;
    }

    VkPipelineShaderStageCreateInfo stages[2]{};
    stages[0].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    stages[0].stage = VK_SHADER_STAGE_VERTEX_BIT;
    stages[0].module = vs;
    stages[0].pName = "main";
    stages[1].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    stages[1].stage = VK_SHADER_STAGE_FRAGMENT_BIT;
    stages[1].module = fs;
    stages[1].pName = "main";

    VkVertexInputBindingDescription binding{};
    binding.binding = 0;
    binding.stride = pipeline.layout.stride;
    binding.inputRate = VK_VERTEX_INPUT_RATE_VERTEX;
    VkVertexInputAttributeDescription attributes[8]{};
    const std::uint32_t attributeCount = pipeline.layout.count > 8 ? 8 : pipeline.layout.count;
    for (std::uint32_t i = 0; i < attributeCount; ++i) {
      attributes[i].location = pipeline.layout.attrs[i].location;
      attributes[i].binding = 0;
      attributes[i].format = AttributeFormat(pipeline.layout.attrs[i].components);
      attributes[i].offset = pipeline.layout.attrs[i].byteOffset;
    }
    VkPipelineVertexInputStateCreateInfo vertexInput{};
    vertexInput.sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO;
    vertexInput.vertexBindingDescriptionCount = 1;
    vertexInput.pVertexBindingDescriptions = &binding;
    vertexInput.vertexAttributeDescriptionCount = attributeCount;
    vertexInput.pVertexAttributeDescriptions = attributes;

    VkPipelineInputAssemblyStateCreateInfo inputAssembly{};
    inputAssembly.sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO;
    inputAssembly.topology =
        pipeline.topology == Topology::LineList ? VK_PRIMITIVE_TOPOLOGY_LINE_LIST : VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;

    VkPipelineViewportStateCreateInfo viewportState{};
    viewportState.sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO;
    viewportState.viewportCount = 1;
    viewportState.scissorCount = 1;

    VkPipelineRasterizationStateCreateInfo raster{};
    raster.sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO;
    raster.polygonMode = VK_POLYGON_MODE_FILL;
    raster.cullMode = ToVkCull(pipeline.cull);
    // 负高度视口保持“y 向上”的观感；绕序按实测与 GL 的 CCW 对齐。
    raster.frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE;
    raster.lineWidth = 1.0f;

    VkPipelineMultisampleStateCreateInfo multisample{};
    multisample.sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO;
    multisample.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;

    const bool depthTest = depthFormat != VK_FORMAT_UNDEFINED && pipeline.depthTest != CompareOp::Always;
    VkPipelineDepthStencilStateCreateInfo depthStencil{};
    depthStencil.sType = VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO;
    depthStencil.depthTestEnable = depthTest ? VK_TRUE : VK_FALSE;
    depthStencil.depthWriteEnable = (depthTest && pipeline.depthWrite) ? VK_TRUE : VK_FALSE;
    depthStencil.depthCompareOp = ToVkCompare(pipeline.depthTest);

    VkPipelineColorBlendAttachmentState blendAttachment{};
    blendAttachment.colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT |
                                     VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT;
    if (pipeline.blend == BlendMode::Alpha) {
      blendAttachment.blendEnable = VK_TRUE;
      blendAttachment.srcColorBlendFactor = VK_BLEND_FACTOR_SRC_ALPHA;
      blendAttachment.dstColorBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
      blendAttachment.colorBlendOp = VK_BLEND_OP_ADD;
      blendAttachment.srcAlphaBlendFactor = VK_BLEND_FACTOR_SRC_ALPHA;
      blendAttachment.dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
      blendAttachment.alphaBlendOp = VK_BLEND_OP_ADD;
    } else if (pipeline.blend == BlendMode::Add) {
      blendAttachment.blendEnable = VK_TRUE;
      blendAttachment.srcColorBlendFactor = VK_BLEND_FACTOR_ONE;
      blendAttachment.dstColorBlendFactor = VK_BLEND_FACTOR_ONE;
      blendAttachment.colorBlendOp = VK_BLEND_OP_ADD;
      blendAttachment.srcAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
      blendAttachment.dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
      blendAttachment.alphaBlendOp = VK_BLEND_OP_ADD;
    }
    VkPipelineColorBlendStateCreateInfo colorBlend{};
    colorBlend.sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO;
    colorBlend.attachmentCount = 1;
    colorBlend.pAttachments = &blendAttachment;

    const VkDynamicState dynamicStates[2] = {VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR};
    VkPipelineDynamicStateCreateInfo dynamic{};
    dynamic.sType = VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO;
    dynamic.dynamicStateCount = 2;
    dynamic.pDynamicStates = dynamicStates;

    VkPipelineRenderingCreateInfo rendering{};
    rendering.sType = VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO;
    rendering.colorAttachmentCount = 1;
    rendering.pColorAttachmentFormats = &colorFormat;
    rendering.depthAttachmentFormat = depthFormat;

    VkGraphicsPipelineCreateInfo info{};
    info.sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO;
    info.pNext = &rendering;
    info.stageCount = 2;
    info.pStages = stages;
    info.pVertexInputState = &vertexInput;
    info.pInputAssemblyState = &inputAssembly;
    info.pViewportState = &viewportState;
    info.pRasterizationState = &raster;
    info.pMultisampleState = &multisample;
    info.pDepthStencilState = &depthStencil;
    info.pColorBlendState = &colorBlend;
    info.pDynamicState = &dynamic;
    info.layout = m_pipelineLayout;
    VkPipeline created = VK_NULL_HANDLE;
    const VkResult result = vkCreateGraphicsPipelines(m_device, VK_NULL_HANDLE, 1, &info, nullptr, &created);
    vkDestroyShaderModule(m_device, vs, nullptr);
    vkDestroyShaderModule(m_device, fs, nullptr);
    if (result != VK_SUCCESS) {
      std::fprintf(stderr, "stratum/vk: vkCreateGraphicsPipelines 失败 (color=%d depth=%d)\n",
                   static_cast<int>(colorFormat), static_cast<int>(depthFormat));
      return VK_NULL_HANDLE;
    }
    return created;
  }

  VkDescriptorSet AllocateDrawDescriptor(Handle texture, Handle sampler) {
    VkDescriptorSetAllocateInfo allocate{};
    allocate.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
    allocate.descriptorPool = m_descriptorPool;
    allocate.descriptorSetCount = 1;
    allocate.pSetLayouts = &m_setLayout;
    VkDescriptorSet set = VK_NULL_HANDLE;
    if (vkAllocateDescriptorSets(m_device, &allocate, &set) != VK_SUCCESS) {
      std::fprintf(stderr, "stratum/vk: 描述符集分配失败\n");
      return VK_NULL_HANDLE;
    }
    TextureRes* textureRes = m_textures.Get(texture, HandleKind::Texture);
    SamplerRes* samplerRes = m_samplers.Get(sampler, HandleKind::Sampler);
    if (textureRes == nullptr) textureRes = m_textures.Get(m_dummyTexture, HandleKind::Texture);
    if (samplerRes == nullptr) samplerRes = m_samplers.Get(m_dummySampler, HandleKind::Sampler);
    VkImageView view = textureRes != nullptr ? textureRes->view : VK_NULL_HANDLE;
    VkImageLayout layout = textureRes != nullptr ? textureRes->layout : VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    VkSampler vkSampler = samplerRes != nullptr ? samplerRes->sampler : VK_NULL_HANDLE;
    if (view == VK_NULL_HANDLE || vkSampler == VK_NULL_HANDLE) {
      std::fprintf(stderr, "stratum/vk: 纹理/采样器不可用（缺省资源未初始化）\n");
      return VK_NULL_HANDLE;
    }

    VkDescriptorBufferInfo bufferInfo = m_frameUboInfo;
    VkDescriptorImageInfo imageInfo{};
    imageInfo.sampler = vkSampler;
    imageInfo.imageView = view;
    imageInfo.imageLayout = layout;

    VkWriteDescriptorSet writes[2]{};
    writes[0].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
    writes[0].dstSet = set;
    writes[0].dstBinding = 0;
    writes[0].descriptorCount = 1;
    writes[0].descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
    writes[0].pBufferInfo = &bufferInfo;
    writes[1].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
    writes[1].dstSet = set;
    writes[1].dstBinding = 2;
    writes[1].descriptorCount = 1;
    writes[1].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    writes[1].pImageInfo = &imageInfo;
    vkUpdateDescriptorSets(m_device, 2, writes, 0, nullptr);
    return set;
  }

  void TransitionImage(VkCommandBuffer cmd, VkImage image, VkImageAspectFlags aspect, VkImageLayout oldLayout,
                       VkImageLayout newLayout) {
    if (oldLayout == newLayout) return;
    VkImageMemoryBarrier barrier{};
    barrier.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
    barrier.oldLayout = oldLayout;
    barrier.newLayout = newLayout;
    barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.image = image;
    barrier.subresourceRange = {aspect, 0, 1, 0, 1};
    if (oldLayout == VK_IMAGE_LAYOUT_UNDEFINED) {
      barrier.srcAccessMask = 0;
    } else {
      barrier.srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT |
                              VK_ACCESS_SHADER_WRITE_BIT | VK_ACCESS_TRANSFER_WRITE_BIT;
    }
    if (newLayout == VK_IMAGE_LAYOUT_PRESENT_SRC_KHR) {
      barrier.dstAccessMask = 0;
    } else {
      barrier.dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT |
                              VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT |
                              VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT | VK_ACCESS_SHADER_READ_BIT |
                              VK_ACCESS_TRANSFER_READ_BIT;
    }
    const VkPipelineStageFlags sourceStage = oldLayout == VK_IMAGE_LAYOUT_UNDEFINED
                                                 ? VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT
                                                 : VK_PIPELINE_STAGE_ALL_COMMANDS_BIT;
    const VkPipelineStageFlags destinationStage = newLayout == VK_IMAGE_LAYOUT_PRESENT_SRC_KHR
                                                      ? VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT
                                                      : VK_PIPELINE_STAGE_ALL_COMMANDS_BIT;
    vkCmdPipelineBarrier(cmd, sourceStage, destinationStage, 0, 0, nullptr, 0, nullptr, 1, &barrier);
  }

  void MemoryBarrier(VkCommandBuffer cmd) {
    VkMemoryBarrier barrier{};
    barrier.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER;
    barrier.srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT |
                            VK_ACCESS_SHADER_WRITE_BIT | VK_ACCESS_TRANSFER_WRITE_BIT;
    barrier.dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT |
                            VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT |
                            VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT | VK_ACCESS_SHADER_READ_BIT |
                            VK_ACCESS_TRANSFER_READ_BIT;
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 1,
                         &barrier, 0, nullptr, 0, nullptr);
  }

  VkCommandBuffer BeginSingleTime() {
    VkCommandBufferAllocateInfo allocate{};
    allocate.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
    allocate.commandPool = m_commandPool;
    allocate.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    allocate.commandBufferCount = 1;
    VkCommandBuffer cmd = VK_NULL_HANDLE;
    if (vkAllocateCommandBuffers(m_device, &allocate, &cmd) != VK_SUCCESS) return VK_NULL_HANDLE;
    VkCommandBufferBeginInfo begin{};
    begin.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
    begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    vkBeginCommandBuffer(cmd, &begin);
    return cmd;
  }

  void EndSingleTime(VkCommandBuffer cmd) {
    vkEndCommandBuffer(cmd);
    VkSubmitInfo submit{};
    submit.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
    submit.commandBufferCount = 1;
    submit.pCommandBuffers = &cmd;
    vkQueueSubmit(m_queue, 1, &submit, VK_NULL_HANDLE);
    vkQueueWaitIdle(m_queue);
    vkFreeCommandBuffers(m_device, m_commandPool, 1, &cmd);
  }

  void AcquireImage() {
    if (m_swapchain == VK_NULL_HANDLE || m_swapchainExtent.width == 0 || m_swapchainExtent.height == 0) return;
    for (int attempt = 0; attempt < 2 && !m_hasAcquired; ++attempt) {
      std::uint32_t imageIndex = 0;
      const VkResult result =
          vkAcquireNextImageKHR(m_device, m_swapchain, UINT64_MAX, m_imageAvailable, VK_NULL_HANDLE, &imageIndex);
      if (result == VK_SUCCESS || result == VK_SUBOPTIMAL_KHR) {
        m_acquiredImage = imageIndex;
        m_hasAcquired = true;
        return;
      }
      if (result == VK_ERROR_OUT_OF_DATE_KHR) {
        RecreateSwapchain();
        continue;
      }
      std::fprintf(stderr, "stratum/vk: vkAcquireNextImageKHR 失败 (%d)\n", static_cast<int>(result));
      return;
    }
  }

  void SubmitFrame() {
    if (!m_frameRecording) {
      m_frameSubmitted = true;
      return;
    }
    if (m_hasAcquired) {
      const VkImageLayout oldLayout = m_swapchainLayouts[m_acquiredImage];
      TransitionImage(m_command, m_swapchainImages[m_acquiredImage], VK_IMAGE_ASPECT_COLOR_BIT, oldLayout,
                      VK_IMAGE_LAYOUT_PRESENT_SRC_KHR);
      m_swapchainLayouts[m_acquiredImage] = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;
    }
    if (m_timestampSupported) {
      vkCmdWriteTimestamp(m_command, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, m_timestampPool, 1);
    }
    vkEndCommandBuffer(m_command);

    VkSubmitInfo submit{};
    submit.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
    const VkPipelineStageFlags waitStage = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
    if (m_hasAcquired) {
      submit.waitSemaphoreCount = 1;
      submit.pWaitSemaphores = &m_imageAvailable;
      submit.pWaitDstStageMask = &waitStage;
    }
    submit.commandBufferCount = 1;
    submit.pCommandBuffers = &m_command;
    const VkResult result = vkQueueSubmit(m_queue, 1, &submit, m_inFlight);
    if (result != VK_SUCCESS) {
      std::fprintf(stderr, "stratum/vk: vkQueueSubmit 失败 (%d)\n", static_cast<int>(result));
    }
    vkWaitForFences(m_device, 1, &m_inFlight, VK_TRUE, UINT64_MAX);
    vkResetFences(m_device, 1, &m_inFlight);
    if (m_timestampSupported) {
      std::uint64_t stamps[kTimestampQueryCount] = {};
      const std::uint32_t queryCount = kTimestampBase + m_passCount * 2;
      const VkResult query = vkGetQueryPoolResults(m_device, m_timestampPool, 0, queryCount, sizeof(stamps),
                                                   stamps, sizeof(std::uint64_t), VK_QUERY_RESULT_64_BIT);
      if (query == VK_SUCCESS) {
        const double period = static_cast<double>(m_timestampPeriodNs) * 1e-6;
        double labelMs[kPassLabelCount] = {};
        bool labelSeen[kPassLabelCount] = {};
        for (std::uint32_t i = 0; i < m_passCount; ++i) {
          const double milliseconds = static_cast<double>(stamps[kTimestampBase + i * 2 + 1] -
                                                         stamps[kTimestampBase + i * 2]) *
                                      period;
          const std::uint32_t label = static_cast<std::uint32_t>(m_passLabels[i]);
          labelMs[label] += milliseconds;
          labelSeen[label] = true;
        }
        char header[192];
        std::snprintf(header, sizeof(header), "stratum/vk: gpu frame=%u total=%.3fms", m_gpuFrameCount,
                      static_cast<double>(stamps[1] - stamps[0]) * period);
        std::string line(header);
        for (std::uint32_t i = 0; i < kPassLabelCount; ++i) {
          if (!labelSeen[i]) continue;
          char part[64];
          std::snprintf(part, sizeof(part), " %s=%.3fms", PassLabelName(static_cast<PassLabel>(i)), labelMs[i]);
          line += part;
        }
        std::printf("%s\n", line.c_str());
      }
    }
    ++m_gpuFrameCount;
    m_frameRecording = false;
    m_frameSubmitted = true;
  }

  PassLabel ClassifyPass(bool backbuffer, bool depthEnabled) {
    PassLabel label = PassLabel::Other;
    if (!backbuffer) {
      label = depthEnabled ? PassLabel::Scene : PassLabel::Post;
    } else if (depthEnabled) {
      label = PassLabel::SceneUi;  // 无后处理：世界+UI 同一个 pass
    } else if (m_lastPassBackbuffer) {
      label = PassLabel::Ui;  // 后处理最后一次写 backbuffer 之后的 UI pass
    } else {
      label = PassLabel::PostFinal;  // FXAA 等最终全屏 pass
    }
    m_lastPassBackbuffer = backbuffer;
    return label;
  }

  void PresentFrame() {
    if (!m_hasAcquired || m_swapchain == VK_NULL_HANDLE) return;
    // SubmitFrame 已等待 fence：GPU 工作完成，present 无需再等信号量。
    VkPresentInfoKHR present{};
    present.sType = VK_STRUCTURE_TYPE_PRESENT_INFO_KHR;
    present.swapchainCount = 1;
    present.pSwapchains = &m_swapchain;
    present.pImageIndices = &m_acquiredImage;
    const VkResult result = vkQueuePresentKHR(m_queue, &present);
    if (result == VK_ERROR_OUT_OF_DATE_KHR || result == VK_SUBOPTIMAL_KHR) {
      // 下一帧 ResizeSwapchain / AcquireImage 会重建；这里不阻塞当前帧。
    }
    m_swapchainLayouts[m_acquiredImage] = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;
    m_hasAcquired = false;
  }

  GLFWwindow* m_window = nullptr;
  bool m_valid = false;
  bool m_vsync = true;
  Extent2D m_extent{};
  Caps m_caps{};
  Stats m_stats{};

  VkInstance m_instance = VK_NULL_HANDLE;
  VkSurfaceKHR m_surface = VK_NULL_HANDLE;
  VkDebugUtilsMessengerEXT m_debugMessenger = VK_NULL_HANDLE;
  bool m_validationEnabled = false;
  VkPhysicalDevice m_physical = VK_NULL_HANDLE;
  VkDevice m_device = VK_NULL_HANDLE;
  VkQueue m_queue = VK_NULL_HANDLE;
  std::uint32_t m_queueFamily = 0;

  VkSwapchainKHR m_swapchain = VK_NULL_HANDLE;
  VkFormat m_swapchainFormat = VK_FORMAT_UNDEFINED;
  Extent2D m_swapchainExtent{};
  std::vector<VkImage> m_swapchainImages;
  std::vector<VkImageView> m_swapchainViews;
  std::vector<VkImageLayout> m_swapchainLayouts;
  DepthTarget m_swapchainDepth;
  bool m_swapchainCanTransfer = false;

  VkCommandPool m_commandPool = VK_NULL_HANDLE;
  VkCommandBuffer m_command = VK_NULL_HANDLE;
  VkSemaphore m_imageAvailable = VK_NULL_HANDLE;
  VkFence m_inFlight = VK_NULL_HANDLE;
  VkQueryPool m_timestampPool = VK_NULL_HANDLE;
  bool m_timestampSupported = false;
  float m_timestampPeriodNs = 0.0f;
  std::uint32_t m_gpuFrameCount = 0;
  std::uint32_t m_passIndexInFrame = 0;
  std::uint32_t m_passCount = 0;
  bool m_lastPassBackbuffer = false;
  PassLabel m_passLabels[kMaxPassTimestamps] = {};

  VkDescriptorSetLayout m_setLayout = VK_NULL_HANDLE;
  VkPipelineLayout m_pipelineLayout = VK_NULL_HANDLE;
  VkDescriptorPool m_descriptorPool = VK_NULL_HANDLE;
  VkBuffer m_frameUbo = VK_NULL_HANDLE;
  VkDeviceMemory m_frameUboMemory = VK_NULL_HANDLE;
  void* m_frameUboMapped = nullptr;
  VkDescriptorBufferInfo m_frameUboInfo{};
  VkDescriptorBufferInfo m_frameUboInfos[kFrameUboSlotCount] = {};
  std::uint32_t m_frameUboSlot = 0;      // 最近一次上传使用的槽（draw 时据此校验描述符集）
  std::uint32_t m_frameUboUploads = 0;   // 本帧已上传次数，BeginFrame 归零
  std::uint32_t m_currentSetSlot = kInvalidFrameUboSlot;

  VkBuffer m_readbackBuffer = VK_NULL_HANDLE;
  VkDeviceMemory m_readbackMemory = VK_NULL_HANDLE;
  void* m_readbackMapped = nullptr;

  bool m_frameRecording = false;
  bool m_frameSubmitted = true;
  bool m_hasAcquired = false;
  std::uint32_t m_acquiredImage = 0;

  bool m_inPass = false;
  Handle m_passColorTarget = kInvalidHandle;
  Extent2D m_passExtent{};
  VkFormat m_passColorFormat = VK_FORMAT_UNDEFINED;
  VkFormat m_passDepthFormat = VK_FORMAT_UNDEFINED;
  Viewport m_viewportGl{};

  Handle m_boundPipeline = kInvalidHandle;
  VkPipeline m_boundVariant = VK_NULL_HANDLE;
  Handle m_boundVertexBuffer = kInvalidHandle;
  Handle m_currentTexture = kInvalidHandle;
  Handle m_currentSampler = kInvalidHandle;
  VkDescriptorSet m_currentSet = VK_NULL_HANDLE;

  Handle m_backBuffer = kInvalidHandle;
  Handle m_commandHandle = kInvalidHandle;
  Handle m_dummyTexture = kInvalidHandle;
  Handle m_dummySampler = kInvalidHandle;

  std::unordered_map<Handle, DepthTarget> m_depthTargets;
  Pool<BufferRes> m_buffers;
  Pool<TextureRes> m_textures;
  Pool<SamplerRes> m_samplers;
  Pool<ShaderRes> m_shaders;
  Pool<PipelineRes> m_pipelines;
  Pool<CmdRes> m_commands;
};

}  // namespace

std::unique_ptr<IRHI> CreateVulkanBackend(const SwapchainDesc& desc) {
  auto backend = std::make_unique<VulkanBackend>(desc);
  if (!backend->Initialize()) return nullptr;
  return backend;
}

}  // namespace stratum::rhi
