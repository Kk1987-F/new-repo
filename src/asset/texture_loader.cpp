#include "stratum/asset/texture.h"

#include <cstring>
#include <vector>

namespace stratum::asset {
namespace {

struct Rgba {
  std::uint8_t r = 255;
  std::uint8_t g = 255;
  std::uint8_t b = 255;
  std::uint8_t a = 255;
};

constexpr Rgba kPalette[16] = {
    {232, 76, 61, 255},   {242, 155, 51, 255},  {242, 217, 64, 255},  {115, 204, 89, 255},
    {64, 191, 184, 255},  {71, 140, 230, 255},  {140, 102, 217, 255}, {217, 89, 179, 255},
    {242, 217, 204, 255}, {179, 191, 204, 255}, {115, 140, 166, 255}, {242, 242, 242, 255},
    {217, 140, 89, 255},  {140, 191, 115, 255}, {89, 115, 179, 255},  {204, 204, 115, 255},
};

}  // namespace

Texture2D CreateCheckerAtlas(rhi::IRHI& rhi, std::uint32_t columns, std::uint32_t rows) {
  Texture2D result;
  result.columns = columns;
  result.rows = rows;
  constexpr std::uint32_t kCell = 64;
  result.width = columns * kCell;
  result.height = rows * kCell;
  std::vector<std::uint8_t> pixels(static_cast<std::size_t>(result.width) * result.height * 4u, 255);

  for (std::uint32_t row = 0; row < rows; ++row) {
    for (std::uint32_t col = 0; col < columns; ++col) {
      const Rgba base = kPalette[(row * columns + col) % 16];
      for (std::uint32_t y = 0; y < kCell; ++y) {
        for (std::uint32_t x = 0; x < kCell; ++x) {
          Rgba color = base;
          const bool border = x < 3 || y < 3 || x >= kCell - 3 || y >= kCell - 3;
          const bool stripe = ((x + y) / 8) % 2 == 0;
          if (border) {
            color = {255, 255, 255, 235};
          } else if (stripe) {
            color.r = static_cast<std::uint8_t>(color.r * 0.82f);
            color.g = static_cast<std::uint8_t>(color.g * 0.82f);
            color.b = static_cast<std::uint8_t>(color.b * 0.82f);
          }
          const std::uint32_t px = col * kCell + x;
          const std::uint32_t py = row * kCell + y;
          const std::size_t offset =
              (static_cast<std::size_t>(py) * result.width + px) * 4u;
          pixels[offset + 0] = color.r;
          pixels[offset + 1] = color.g;
          pixels[offset + 2] = color.b;
          pixels[offset + 3] = color.a;
        }
      }
    }
  }

  // OpenGL 纹理第 0 行对应 v=0（视觉底部）；CPU 图集从上到下生成，上传前翻转行序。
  std::vector<std::uint8_t> upload(pixels.size());
  const std::size_t rowBytes = static_cast<std::size_t>(result.width) * 4u;
  for (std::uint32_t y = 0; y < result.height; ++y) {
    std::memcpy(upload.data() + static_cast<std::size_t>(y) * rowBytes,
                pixels.data() + static_cast<std::size_t>(result.height - 1 - y) * rowBytes, rowBytes);
  }

  rhi::TextureDesc desc;
  desc.size = {result.width, result.height};
  desc.format = rhi::TextureFormat::RGBA8_UNorm;
  desc.pixels = upload.data();
  desc.debugName = "sprite.atlas";
  result.texture = rhi.CreateTexture(desc);

  rhi::SamplerDesc samplerDesc;
  samplerDesc.linear = true;
  samplerDesc.repeat = false;
  result.sampler = rhi.CreateSampler(samplerDesc);
  return result;
}

}  // namespace stratum::asset
