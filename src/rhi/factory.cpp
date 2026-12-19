// §3.1 I4：唯一后端分派点。上层不得 #ifdef STRATUM_GL。
#include "stratum/rhi/irhi.h"

#include "gl/gl_backend.h"
#include "null/null_backend.h"
#include "vulkan/vulkan_backend.h"

namespace stratum::rhi {

std::unique_ptr<IRHI> CreateRHIBackend(BackendKind kind, const SwapchainDesc& desc) {
  switch (kind) {
    case BackendKind::Null:
      return CreateNullBackend(desc);
    case BackendKind::OpenGL:
      return CreateGLBackend(desc);
    case BackendKind::Vulkan:
      return CreateVulkanBackend(desc);
  }
  return nullptr;
}

}  // namespace stratum::rhi
