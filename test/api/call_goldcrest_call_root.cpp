#include <cstdio>
#include <cstring>

#include "goldcrest.hpp"
#include "../test.h"

int callGoldcrestCallRootRunTests(goldcrest::Vm& vm)
{
  int exitCode = 0;
  const goldcrest::Handle testClass =
      vm.variable("./test/api/call_goldcrest_call_root", "Test");

  const goldcrest::Handle run = vm.method("run()");

  const goldcrest::Result result = vm.call(testClass, run);
  if (!result && result.error() == goldcrest::Failure::Runtime)
  {
    exitCode = GOLDCREST_EX_SOFTWARE;
  }
  else
  {
    printf("Missing runtime error.\n");
  }
  return exitCode;
}
