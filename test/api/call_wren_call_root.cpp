#include <cstdio>
#include <cstring>

#include "wren.hpp"
#include "../test.h"

int callWrenCallRootRunTests(wren::Vm& vm)
{
  int exitCode = 0;
  const wren::Handle testClass =
      vm.variable("./test/api/call_wren_call_root", "Test");

  const wren::Handle run = vm.method("run()");

  const wren::Result result = vm.call(testClass, run);
  if (!result && result.error() == wren::Failure::Runtime)
  {
    exitCode = WREN_EX_SOFTWARE;
  }
  else
  {
    printf("Missing runtime error.\n");
  }
  return exitCode;
}
