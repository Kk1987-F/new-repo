// stb_truetype 烘焙 ASCII 32..126 到 1024x512 RGBA 图集；UV 已换算为 GL 的 v=0 在底部。
#include "stratum/asset/font_atlas.h"

#include <cstdint>
#include <cstring>
#include <vector>

#include <stb_truetype.h>

#include "io_util.h"

namespace stratum::asset {

bool FontAtlas::Bake(rhi::IRHI& rhi, const std::string& ttfPath, float pixelHeight, std::string* error) {
  std::vector<std::uint8_t> fontData;
  if (!ReadFileBytes(ttfPath, &fontData, error)) return false;
  if (fontData.empty()) {
    if (error != nullptr) *error = "empty font file";
    return false;
  }

  stbtt_fontinfo info;
  const int offset = stbtt_GetFontOffsetForIndex(fontData.data(), 0);
  if (offset < 0 || stbtt_InitFont(&info, fontData.data(), offset) == 0) {
    if (error != nullptr) *error = "stb_truetype: InitFont failed";
    return false;
  }
  const float scale = stbtt_ScaleForPixelHeight(&info, pixelHeight);
  int ascent = 0;
  int descent = 0;
  int lineGap = 0;
  stbtt_GetFontVMetrics(&info, &ascent, &descent, &lineGap);
  m_pixelHeight = pixelHeight;
  m_lineHeight = static_cast<float>(ascent - descent + lineGap) * scale;

  constexpr int kWidth = 1024;
  constexpr int kHeight = 512;
  constexpr int kCell = 64;
  constexpr int kColumns = kWidth / kCell;
  std::vector<std::uint8_t> pixels(static_cast<std::size_t>(kWidth) * kHeight * 4u, 0);

  for (int codepoint = 32; codepoint <= 126; ++codepoint) {
    int advanceWidth = 0;
    int leftSideBearing = 0;
    stbtt_GetCodepointHMetrics(&info, codepoint, &advanceWidth, &leftSideBearing);
    int w = 0;
    int h = 0;
    int xoff = 0;
    int yoff = 0;
    unsigned char* bitmap = stbtt_GetCodepointBitmap(&info, scale, scale, codepoint, &w, &h, &xoff, &yoff);
    const int index = codepoint - 32;
    const int cellX = (index % kColumns) * kCell;
    const int cellY = (index / kColumns) * kCell;
    const int px = cellX + 4;
    const int py = cellY + 4;

    Glyph glyph;
    glyph.advance = static_cast<float>(advanceWidth) * scale;
    glyph.width = static_cast<float>(w);
    glyph.height = static_cast<float>(h);
    glyph.xoff = static_cast<float>(xoff);
    glyph.yoff = static_cast<float>(yoff);
    if (bitmap != nullptr && w > 0 && h > 0) {
      const int copyW = w < kCell - 8 ? w : kCell - 8;
      const int copyH = h < kCell - 8 ? h : kCell - 8;
      for (int row = 0; row < copyH; ++row) {
        for (int col = 0; col < copyW; ++col) {
          const std::size_t dst = (static_cast<std::size_t>(py + row) * kWidth + static_cast<std::size_t>(px + col)) * 4u;
          pixels[dst + 0] = 255;
          pixels[dst + 1] = 255;
          pixels[dst + 2] = 255;
          pixels[dst + 3] = bitmap[static_cast<std::size_t>(row) * static_cast<std::size_t>(w) +
                                  static_cast<std::size_t>(col)];
        }
      }
      stbtt_FreeBitmap(bitmap, nullptr);
      glyph.u0 = static_cast<float>(px) / static_cast<float>(kWidth);
      glyph.u1 = static_cast<float>(px + copyW) / static_cast<float>(kWidth);
      glyph.v0 = 1.0f - static_cast<float>(py + copyH) / static_cast<float>(kHeight);
      glyph.v1 = 1.0f - static_cast<float>(py) / static_cast<float>(kHeight);
    }
    m_glyphs[index] = glyph;
  }

  // 纯白块：给面板/进度条留一个图集槽位，保持“一次 draw 画完 HUD”。
  const int whiteX = 15 * kCell + 8;
  const int whiteY = 7 * kCell + 8;
  for (int row = 0; row < 24; ++row) {
    for (int col = 0; col < 24; ++col) {
      const std::size_t dst =
          (static_cast<std::size_t>(whiteY + row) * kWidth + static_cast<std::size_t>(whiteX + col)) * 4u;
      pixels[dst + 0] = 255;
      pixels[dst + 1] = 255;
      pixels[dst + 2] = 255;
      pixels[dst + 3] = 255;
    }
  }
  m_whiteU0 = static_cast<float>(whiteX) / static_cast<float>(kWidth);
  m_whiteU1 = static_cast<float>(whiteX + 24) / static_cast<float>(kWidth);
  m_whiteV0 = 1.0f - static_cast<float>(whiteY + 24) / static_cast<float>(kHeight);
  m_whiteV1 = 1.0f - static_cast<float>(whiteY) / static_cast<float>(kHeight);

  // OpenGL 纹理第 0 行对应 v=0（视觉底部）；CPU 图集是从上到下写入的，上传前翻转行序。
  std::vector<std::uint8_t> upload(pixels.size());
  const std::size_t rowBytes = static_cast<std::size_t>(kWidth) * 4u;
  for (int y = 0; y < kHeight; ++y) {
    std::memcpy(upload.data() + static_cast<std::size_t>(y) * rowBytes,
                pixels.data() + static_cast<std::size_t>(kHeight - 1 - y) * rowBytes, rowBytes);
  }

  rhi::TextureDesc textureDesc;
  textureDesc.size = {static_cast<std::uint32_t>(kWidth), static_cast<std::uint32_t>(kHeight)};
  textureDesc.format = rhi::TextureFormat::RGBA8_UNorm;
  textureDesc.pixels = upload.data();
  textureDesc.debugName = "font.atlas";
  m_texture = rhi.CreateTexture(textureDesc);

  rhi::SamplerDesc samplerDesc;
  samplerDesc.linear = true;
  samplerDesc.repeat = false;
  m_sampler = rhi.CreateSampler(samplerDesc);
  return m_texture != rhi::kInvalidHandle && m_sampler != rhi::kInvalidHandle;
}

void FontAtlas::Destroy(rhi::IRHI& rhi) {
  if (m_texture != rhi::kInvalidHandle) rhi.Destroy(m_texture);
  if (m_sampler != rhi::kInvalidHandle) rhi.Destroy(m_sampler);
  m_texture = rhi::kInvalidHandle;
  m_sampler = rhi::kInvalidHandle;
}

const Glyph* FontAtlas::GlyphFor(char c) const {
  const auto code = static_cast<unsigned char>(c);
  if (code < 32 || code > 126) return nullptr;
  return &m_glyphs[code - 32];
}

}  // namespace stratum::asset
