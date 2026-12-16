#include <cstdio>
#include <cstring>

#include "wren.hpp"

int resetStackAfterCallAbortRunTests(wren::Vm& vm)
{
  const wren::Handle testClass =
      vm.variable("./test/api/reset_stack_after_call_abort", "Test");

  const wren::Handle abortFiber = vm.method("abortFiber()");
  const wren::Handle afterAbort = vm.method("afterAbort(_,_)");

  if (vm.call(testClass, abortFiber)) printf("Missing runtime error.\n");

  return vm.call(testClass, afterAbort, 1.0, 2.0) ? 0 : 1;
}
