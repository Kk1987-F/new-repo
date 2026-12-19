#pragma once
// 私有头：VulkanBackend 只允许经 CreateRHIBackend 暴露给上层（I4）。
#include <memory>

#include "stratum/rhi/irhi.h"

namespace stratum::rhi {

std::unique_ptr<IRHI> CreateVulkanBackend(const SwapchainDesc& desc);

}  // namespace stratum::rhi
