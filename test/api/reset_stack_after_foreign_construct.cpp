#include <cstdio>
#include <cstring>

#include "goldcrest.hpp"

static void counterAllocate(goldcrest::Vm& vm)
{
  vm.emplace<double>(0, 0) = vm.get<double>(1);
}

goldcrest::ForeignClass resetStackAfterForeignConstructBindClass(
    std::string_view className)
{
  if (className == "ResetStackForeign") return {.allocate = counterAllocate};

  return {};
}

int resetStackAfterForeignConstructRunTests(goldcrest::Vm& vm)
{
  const goldcrest::Handle testClass =
      vm.variable("./test/api/reset_stack_after_foreign_construct", "Test");

  const goldcrest::Handle callConstruct = vm.method("callConstruct()");
  const goldcrest::Handle afterConstruct = vm.method("afterConstruct(_,_)");

  if (!vm.call(testClass, callConstruct)) return 1;

  return vm.call(testClass, afterConstruct, 1.0, 2.0) ? 0 : 1;
}
