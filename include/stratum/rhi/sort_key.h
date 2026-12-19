#pragma once
// §4：深度量化与排序键，全工程唯一真相源。
// 除 KeyLess 外，任何地方不得对 depth 做 1-d01 或 0xFFFFFF-d 之类的反转。
#include <cstdint>

namespace stratum::rhi {

// §4.3 冻结的 layer 分配表（节选锚点；新增内容只能进已声明的空档）。
// 提交方必须直接使用这里的常量，禁止自行计算 layer。
namespace layer {
inline constexpr std::uint8_t kOpaque3D = 0x00;           // 0x00-0x2F 不透明 3D，近→远
inline constexpr std::uint8_t kOpaqueWorld2D = 0x30;      // 0x30-0x3F 世界 2D 贴花，近→远
inline constexpr std::uint8_t kTransparent3D = 0x40;      // 0x40-0x5F 透明 3D，远→近
inline constexpr std::uint8_t kDebugLines3D = 0x5E;       // 透明段内的调试线
inline constexpr std::uint8_t kTransparentWorld2D = 0x60; // 0x60-0x7F 透明世界 2D，远→近
inline constexpr std::uint8_t kScreen2D = 0x80;           // 0x80-0xAF 屏幕 2D，忽略 depth
inline constexpr std::uint8_t kHud = 0x90;                // 屏幕 2D 内的 HUD 图形
inline constexpr std::uint8_t kUi = 0xB0;                 // 0xB0-0xDF UI 文字/面板
inline constexpr std::uint8_t kOverlay = 0xE0;            // 0xE0-0xFF 调试浮层
}  // namespace layer

namespace sort {

inline constexpr std::uint32_t kDepthMax = 0xFFFFFFu;  // 24bit

// §4.2：单调非减、无溢出、无 UB。d01 越小 = 越近。
// NaN 归 0（最近）；调用方负责 stats.nanDepth++ 与 Debug 断点。
inline std::uint32_t QuantizeDepth(float d01) noexcept {
  if (!(d01 > 0.0f)) return 0u;         // 命中 d<=0、-0.0f、NaN
  if (d01 >= 1.0f) return kDepthMax;    // 命中 d>=1、+inf
  return static_cast<std::uint32_t>(d01 * 16777215.0f);  // d01<1 ⇒ 积 < 2^24，截断即 floor
}

// §4.3 位域布局（冻结，存储契约）：
//   bit 63..56 layer(8) | 55..40 material(16) | 39..16 depth(24) | 15..0 index(16)
struct SortKey {
  std::uint64_t bits = 0;

  static SortKey Build(std::uint8_t layer, std::uint16_t material, std::uint32_t depth24,
                       std::uint16_t index) noexcept {
    return SortKey{(std::uint64_t(layer) << 56) | (std::uint64_t(material) << 40) |
                   (std::uint64_t(depth24 & kDepthMax) << 16) | std::uint64_t(index)};
  }

  std::uint8_t layer() const noexcept { return std::uint8_t(bits >> 56); }
  std::uint16_t material() const noexcept { return std::uint16_t((bits >> 40) & 0xFFFFu); }
  std::uint32_t depth() const noexcept { return std::uint32_t((bits >> 16) & kDepthMax); }
  std::uint16_t index() const noexcept { return std::uint16_t(bits & 0xFFFFu); }
  std::uint8_t cls() const noexcept { return std::uint8_t(layer() >> 6); }  // 0 不透明 / 1 透明 / 2,3 屏幕
};

// §4.4 唯一合法比较器。排序方向只由 layer 的两个 bit 在此决定，depth 数值永不反转。
inline bool KeyLess(const SortKey& a, const SortKey& b) noexcept {
  if (a.layer() != b.layer()) return a.layer() < b.layer();
  switch (a.cls()) {
    case 0:  // 不透明：近 → 远
      if (a.depth() != b.depth()) return a.depth() < b.depth();
      if (a.material() != b.material()) return a.material() < b.material();
      break;
    case 1:  // 透明：远 → 近
      if (a.depth() != b.depth()) return a.depth() > b.depth();
      if (a.material() != b.material()) return a.material() < b.material();
      break;
    default:  // 屏幕空间：忽略 depth
      if (a.material() != b.material()) return a.material() < b.material();
      break;
  }
  return a.index() < b.index();  // 平局 → 提交顺序
}

}  // namespace sort
}  // namespace stratum::rhi
