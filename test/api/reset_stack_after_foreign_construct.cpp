#include <cstdio>
#include <cstring>

#include "wren.hpp"

static void counterAllocate(wren::Vm& vm)
{
  vm.emplace<double>(0, 0) = vm.get<double>(1);
}

wren::ForeignClass resetStackAfterForeignConstructBindClass(
    std::string_view className)
{
  if (className == "ResetStackForeign") return {.allocate = counterAllocate};

  return {};
}

int resetStackAfterForeignConstructRunTests(wren::Vm& vm)
{
  const wren::Handle testClass =
      vm.variable("./test/api/reset_stack_after_foreign_construct", "Test");

  const wren::Handle callConstruct = vm.method("callConstruct()");
  const wren::Handle afterConstruct = vm.method("afterConstruct(_,_)");

  if (!vm.call(testClass, callConstruct)) return 1;

  return vm.call(testClass, afterConstruct, 1.0, 2.0) ? 0 : 1;
}
