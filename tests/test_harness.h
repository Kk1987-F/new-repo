#pragma once
// 极简测试骨架：W0 不引入第三方依赖，保证 G0 可离线构建。
#include <cstdio>

namespace stratum::test {
extern int g_checks;
extern int g_failures;
}  // namespace stratum::test

#define EXPECT_TRUE(cond)                                          \
  do {                                                             \
    ++::stratum::test::g_checks;                                   \
    if (!(cond)) {                                                 \
      ++::stratum::test::g_failures;                               \
      std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);  \
    }                                                              \
  } while (0)

#define EXPECT_EQ(actual, expected)                                                          \
  do {                                                                                       \
    ++::stratum::test::g_checks;                                                             \
    const long long s_actual = static_cast<long long>(actual);                               \
    const long long s_expected = static_cast<long long>(expected);                           \
    if (s_actual != s_expected) {                                                            \
      ++::stratum::test::g_failures;                                                         \
      std::printf("FAIL %s:%d: %s = %lld, expected %lld\n", __FILE__, __LINE__, #actual,     \
                  s_actual, s_expected);                                                     \
    }                                                                                        \
  } while (0)

#define EXPECT_EQ_U64(actual, expected)                                                      \
  do {                                                                                       \
    ++::stratum::test::g_checks;                                                             \
    const unsigned long long s_actual = static_cast<unsigned long long>(actual);             \
    const unsigned long long s_expected = static_cast<unsigned long long>(expected);         \
    if (s_actual != s_expected) {                                                            \
      ++::stratum::test::g_failures;                                                         \
      std::printf("FAIL %s:%d: %s = 0x%llX, expected 0x%llX\n", __FILE__, __LINE__, #actual, \
                  s_actual, s_expected);                                                     \
    }                                                                                        \
  } while (0)
