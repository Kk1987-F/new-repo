#pragma once
// 纹理：P0 使用程序化图集（单图集 → 世界 2D 一次 draw），接口可替换为磁盘贴图。
#include <cstdint>

#include "stratum/rhi/irhi.h"

namespace stratum::asset {

struct Texture2D {
  rhi::Handle texture = rhi::kInvalidHandle;
  rhi::Handle sampler = rhi::kInvalidHandle;
  std::uint32_t width = 0;
  std::uint32_t height = 0;
  std::uint32_t columns = 0;
  std::uint32_t rows = 0;
};

Texture2D CreateCheckerAtlas(rhi::IRHI& rhi, std::uint32_t columns, std::uint32_t rows);

}  // namespace stratum::asset
