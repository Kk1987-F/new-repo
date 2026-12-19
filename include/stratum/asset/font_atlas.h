#pragma once
// 字体图集：stb_truetype 烘焙 ASCII 到单张 RGBA 图集（P0 的 HUD/浮层共用一次 draw）。
#include <cstdint>
#include <string>

#include "stratum/rhi/irhi.h"

namespace stratum::asset {

struct Glyph {
  float u0 = 0.0f;
  float v0 = 0.0f;
  float u1 = 0.0f;
  float v1 = 0.0f;
  float advance = 0.0f;
  float width = 0.0f;
  float height = 0.0f;
  float xoff = 0.0f;
  float yoff = 0.0f;
};

class FontAtlas {
 public:
  bool Bake(rhi::IRHI& rhi, const std::string& ttfPath, float pixelHeight, std::string* error);
  void Destroy(rhi::IRHI& rhi);

  const Glyph* GlyphFor(char c) const;
  float LineHeight() const { return m_lineHeight; }
  float PixelHeight() const { return m_pixelHeight; }

  rhi::Handle Texture() const { return m_texture; }
  rhi::Handle Sampler() const { return m_sampler; }
  std::uint16_t AtlasId() const { return m_atlasId; }
  void SetAtlasId(std::uint16_t id) { m_atlasId = id; }

  float WhiteU0() const { return m_whiteU0; }
  float WhiteV0() const { return m_whiteV0; }
  float WhiteU1() const { return m_whiteU1; }
  float WhiteV1() const { return m_whiteV1; }

 private:
  Glyph m_glyphs[96]{};  // ASCII 32..126
  float m_lineHeight = 0.0f;
  float m_pixelHeight = 0.0f;
  rhi::Handle m_texture = rhi::kInvalidHandle;
  rhi::Handle m_sampler = rhi::kInvalidHandle;
  std::uint16_t m_atlasId = 0;
  float m_whiteU0 = 0.0f;
  float m_whiteV0 = 0.0f;
  float m_whiteU1 = 0.0f;
  float m_whiteV1 = 0.0f;
};

}  // namespace stratum::asset
