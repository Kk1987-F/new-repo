#include <cstdio>

#include "test_harness.h"

namespace stratum::test {
int g_checks = 0;
int g_failures = 0;
}  // namespace stratum::test

void RunSortKeyTests();
void RunRenderQueueTests();
void RunSceneDocumentTests();

int main() {
  RunSortKeyTests();
  RunRenderQueueTests();
  RunSceneDocumentTests();
  std::printf("stratum_tests: checks=%d failures=%d\n", stratum::test::g_checks, stratum::test::g_failures);
  return stratum::test::g_failures == 0 ? 0 : 1;
}
