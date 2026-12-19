// §4.7：13 组顺序 + 9 个边界 + 200k 单调 + 1e6 值域 + 反对称/传递 + 稳定性。
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <iterator>
#include <limits>
#include <random>
#include <string>
#include <utility>
#include <vector>

#include "stratum/rhi/sort_key.h"
#include "test_harness.h"

namespace {

using stratum::rhi::sort::KeyLess;
using stratum::rhi::sort::QuantizeDepth;
using stratum::rhi::sort::SortKey;

struct KeyCase {
  const char* name;
  std::uint8_t layer;
  std::uint16_t material;
  float d01;
  std::uint32_t depth24;
  std::uint16_t index;
  std::uint64_t bits;
};

// §4.7 场景表：material 编号故意与期望顺序相反，用于区分 depth 优先与 material 优先。
constexpr KeyCase kCases[] = {
    {"A", 0x00, 3, 0.10f, 1677721u, 0, 0x0000031999990000ull},
    {"B", 0x00, 9, 0.90f, 15099493u, 1, 0x000009E666650001ull},
    {"C", 0x00, 9, 0.50f, 8388607u, 2, 0x0000097FFFFF0002ull},
    {"D", 0x00, 2, 0.50f, 8388607u, 12, 0x0000027FFFFF000Cull},
    {"E", 0x30, 4, 0.30f, 5033164u, 3, 0x3000044CCCCC0003ull},
    {"F", 0x40, 5, 0.80f, 13421772u, 4, 0x400005CCCCCC0004ull},
    {"G", 0x40, 1, 0.20f, 3355443u, 5, 0x4000013333330005ull},
    {"H", 0x5E, 0, 0.60f, 10066329u, 7, 0x5E00009999990007ull},
    {"I", 0x60, 0, 0.40f, 6710886u, 6, 0x6000006666660006ull},
    {"J", 0x90, 0, 0.00f, 0u, 8, 0x9000000000000008ull},
    {"K", 0xB0, 0, 0.90f, 15099493u, 9, 0xB00000E666650009ull},
    {"L", 0xB0, 0, 0.10f, 1677721u, 10, 0xB00000199999000Aull},
    {"M", 0xE0, 0, 0.00f, 0u, 11, 0xE00000000000000Bull},
};

constexpr char kExpectedOrder[] = "ADCBEFGHIJKLM";

void ExpectString(const char* actual, const char* expected, int line) {
  ++stratum::test::g_checks;
  if (std::strcmp(actual, expected) != 0) {
    ++stratum::test::g_failures;
    std::printf("FAIL %s:%d: order=%s expected=%s\n", __FILE__, line, actual, expected);
  }
}

void TestCaseTable() {
  // 1) Build 复现冻结位布局，访问器与输入一致。
  for (const KeyCase& c : kCases) {
    const SortKey key = SortKey::Build(c.layer, c.material, c.depth24, c.index);
    EXPECT_EQ_U64(key.bits, c.bits);
    EXPECT_EQ(key.layer(), c.layer);
    EXPECT_EQ(key.material(), c.material);
    EXPECT_EQ(key.depth(), c.depth24);
    EXPECT_EQ(key.index(), c.index);

    // 2) depth24 必须等于 QuantizeDepth(d01)，把 §4.2 与 §4.7 钉在一起。
    EXPECT_EQ(QuantizeDepth(c.d01), c.depth24);
  }

  // 3) 按唯一比较器排序，13 个名字必须与期望序一致。
  std::vector<const KeyCase*> items;
  items.reserve(std::size(kCases));
  for (const KeyCase& c : kCases) items.push_back(&c);

  std::stable_sort(items.begin(), items.end(), [](const KeyCase* a, const KeyCase* b) {
    return KeyLess(SortKey{a->bits}, SortKey{b->bits});
  });

  std::string order;
  order.reserve(items.size());
  for (const KeyCase* c : items) order += c->name[0];
  ExpectString(order.c_str(), kExpectedOrder, __LINE__);

  // 4) 反例：raw bits 升序 ≠ 契约顺序，证明必须用 KeyLess。
  const SortKey f = SortKey::Build(0x40, 5, 13421772u, 4);
  const SortKey g = SortKey::Build(0x40, 1, 3355443u, 5);
  EXPECT_TRUE(g.bits < f.bits);   // material 处于高位：G 的 bits 更小
  EXPECT_TRUE(KeyLess(f, g));     // 但透明段要求远的 F 先画

  const SortKey k = SortKey::Build(0xB0, 0, 15099493u, 9);
  const SortKey l = SortKey::Build(0xB0, 0, 1677721u, 10);
  EXPECT_TRUE(l.bits < k.bits);   // depth 使 L 的 bits 更小
  EXPECT_TRUE(KeyLess(k, l));     // 屏幕空间忽略 depth，按 index 排

  // 5) layer 的 bit7/bit6 编码：0 不透明 / 1 透明 / 2,3 屏幕。
  EXPECT_EQ(SortKey::Build(0x30, 0, 0, 0).cls(), 0);
  EXPECT_EQ(SortKey::Build(0x40, 0, 0, 0).cls(), 1);
  EXPECT_EQ(SortKey::Build(0x80, 0, 0, 0).cls(), 2);
  EXPECT_EQ(SortKey::Build(0xE0, 0, 0, 0).cls(), 3);
}

void TestBoundaries() {
  EXPECT_EQ(QuantizeDepth(0.0f), 0u);
  EXPECT_EQ(QuantizeDepth(1.0f), 16777215u);
  EXPECT_EQ(QuantizeDepth(std::numeric_limits<float>::quiet_NaN()), 0u);
  EXPECT_EQ(QuantizeDepth(-0.3f), 0u);
  EXPECT_EQ(QuantizeDepth(-0.0f), 0u);
  EXPECT_EQ(QuantizeDepth(2.0f), 16777215u);
  EXPECT_EQ(QuantizeDepth(std::numeric_limits<float>::infinity()), 16777215u);
  EXPECT_EQ(QuantizeDepth(1e-7f), 1u);
  EXPECT_EQ(QuantizeDepth(0.9999999f), 16777213u);
}

void TestMonotonic() {
  std::mt19937 rng(20261219u);
  std::uniform_real_distribution<float> dist(-0.2f, 1.2f);  // 含越界值
  int violations = 0;
  for (int i = 0; i < 200000; ++i) {
    const float a = dist(rng);
    const float b = dist(rng);
    const std::uint32_t qa = QuantizeDepth(a);
    const std::uint32_t qb = QuantizeDepth(b);
    if (a < b && !(qa <= qb)) ++violations;
    if (a == b && qa != qb) ++violations;
  }
  EXPECT_EQ(violations, 0);
}

void TestRange() {
  std::mt19937 rng(42u);
  std::uniform_int_distribution<std::uint32_t> bitsDist(0u, 0xFFFFFFFFu);
  std::uint32_t maxQ = 0;
  bool bad = false;
  for (int i = 0; i < 1000000; ++i) {
    const std::uint32_t raw = bitsDist(rng);
    float value = 0.0f;
    std::memcpy(&value, &raw, sizeof(value));
    const std::uint32_t q = QuantizeDepth(value);
    if (q > stratum::rhi::sort::kDepthMax) bad = true;
    if (q == 0x80000000u) bad = true;  // (uint32)NaN 的典型 UB 产物
    if (q > maxQ) maxQ = q;
  }
  EXPECT_TRUE(!bad);
  EXPECT_TRUE(maxQ <= stratum::rhi::sort::kDepthMax);
}

void TestOrderingAxioms() {
  std::mt19937 rng(7u);
  std::uniform_int_distribution<int> layerDist(0, 255);
  std::uniform_int_distribution<int> materialDist(0, 65535);
  std::uniform_int_distribution<std::uint32_t> depthDist(0u, 0xFFFFFFu);
  std::uniform_int_distribution<int> indexDist(0, 65535);

  std::vector<SortKey> keys;
  for (int i = 0; i < 200; ++i) {
    keys.push_back(SortKey::Build(static_cast<std::uint8_t>(layerDist(rng)),
                                  static_cast<std::uint16_t>(materialDist(rng)), depthDist(rng),
                                  static_cast<std::uint16_t>(indexDist(rng))));
  }

  bool anti = true;
  for (std::size_t i = 0; i < keys.size(); ++i) {
    if (KeyLess(keys[i], keys[i])) anti = false;  // 非自反
    for (std::size_t j = i + 1; j < keys.size(); ++j) {
      if (KeyLess(keys[i], keys[j]) && KeyLess(keys[j], keys[i])) anti = false;
    }
  }
  EXPECT_TRUE(anti);

  std::uniform_int_distribution<std::size_t> pick(0, keys.size() - 1);
  bool trans = true;
  for (int i = 0; i < 20000; ++i) {
    const SortKey& a = keys[pick(rng)];
    const SortKey& b = keys[pick(rng)];
    const SortKey& c = keys[pick(rng)];
    if (KeyLess(a, b) && KeyLess(b, c) && !KeyLess(a, c)) trans = false;
  }
  EXPECT_TRUE(trans);
}

void TestStability() {
  const SortKey same = SortKey::Build(0x00, 1, 12345u, 7);
  std::vector<int> payloads;
  for (int i = 0; i < 100; ++i) payloads.push_back(i);

  std::mt19937 rng(99u);
  std::shuffle(payloads.begin(), payloads.end(), rng);
  std::vector<int> submitted = payloads;

  std::vector<std::pair<SortKey, int>> items;
  items.reserve(payloads.size());
  for (int payload : payloads) items.emplace_back(same, payload);

  std::stable_sort(items.begin(), items.end(),
                   [](const auto& a, const auto& b) { return KeyLess(a.first, b.first); });

  int mismatches = 0;
  for (std::size_t i = 0; i < items.size(); ++i) {
    if (items[i].second != submitted[i]) ++mismatches;
  }
  EXPECT_EQ(mismatches, 0);
}

void TestBuildMask() {
  // Build 只取 depth 的低 24 位（存储契约）。
  const SortKey key = SortKey::Build(0x00, 0, 0x1FFFFFFu, 0);
  EXPECT_EQ(key.depth(), 0xFFFFFFu);
}

}  // namespace

void RunSortKeyTests() {
  TestCaseTable();
  TestBoundaries();
  TestMonotonic();
  TestRange();
  TestOrderingAxioms();
  TestStability();
  TestBuildMask();
}
