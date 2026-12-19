#pragma once
// 私有头：GLBackend 只允许经 CreateRHIBackend 暴露给上层（I4）。
#include <memory>

#include "stratum/rhi/irhi.h"

namespace stratum::rhi {

std::unique_ptr<IRHI> CreateGLBackend(const SwapchainDesc& desc);

}  // namespace stratum::rhi
