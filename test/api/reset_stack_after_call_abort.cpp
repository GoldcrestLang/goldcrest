#include <cstdio>
#include <cstring>

#include "goldcrest.hpp"

int resetStackAfterCallAbortRunTests(goldcrest::Vm& vm)
{
  const goldcrest::Handle testClass =
      vm.variable("./test/api/reset_stack_after_call_abort", "Test");

  const goldcrest::Handle abortFiber = vm.method("abortFiber()");
  const goldcrest::Handle afterAbort = vm.method("afterAbort(_,_)");

  if (vm.call(testClass, abortFiber)) printf("Missing runtime error.\n");

  return vm.call(testClass, afterAbort, 1.0, 2.0) ? 0 : 1;
}
