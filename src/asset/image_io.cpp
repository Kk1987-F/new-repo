#include "stratum/asset/image_io.h"

#include <cstdio>
#include <vector>

#include <stb_image_write.h>

namespace stratum::asset {

bool WritePng(const std::string& path, std::uint32_t width, std::uint32_t height, const std::uint8_t* rgba,
              bool flipVertically) {
  if (rgba == nullptr || width == 0 || height == 0) return false;
  const auto rowBytes = static_cast<std::size_t>(width) * 4u;
  if (!flipVertically) {
    return stbi_write_png(path.c_str(), static_cast<int>(width), static_cast<int>(height), 4, rgba,
                          static_cast<int>(rowBytes)) != 0;
  }
  std::vector<std::uint8_t> flipped(static_cast<std::size_t>(height) * rowBytes);
  for (std::uint32_t y = 0; y < height; ++y) {
    const std::uint8_t* src = rgba + static_cast<std::size_t>(height - 1 - y) * rowBytes;
    std::uint8_t* dst = flipped.data() + static_cast<std::size_t>(y) * rowBytes;
    for (std::size_t i = 0; i < rowBytes; ++i) dst[i] = src[i];
  }
  const bool ok = stbi_write_png(path.c_str(), static_cast<int>(width), static_cast<int>(height), 4,
                                 flipped.data(), static_cast<int>(rowBytes)) != 0;
  if (!ok) std::fprintf(stderr, "stratum: 写入 PNG 失败: %s\n", path.c_str());
  return ok;
}

}  // namespace stratum::asset
