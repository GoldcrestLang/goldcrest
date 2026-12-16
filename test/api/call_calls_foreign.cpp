#include <cstdio>
#include <cstring>

#include "wren.hpp"

static void api(wren::Vm& vm) {
  // Grow the slot array. This should trigger the stack to be moved.
  vm.ensureSlots(10);
  vm.setNewList(0);

  for (int i = 1; i < 10; i++)
  {
    vm.set(i, i);
    vm.insertInList(0, -1, i);
  }
}

wren::ForeignMethod callCallsForeignBindMethod(std::string_view signature)
{
  if (signature == "static CallCallsForeign.api()") return api;

  return nullptr;
}

int callCallsForeignRunTests(wren::Vm& vm)
{
  const wren::Handle apiClass =
      vm.variable("./test/api/call_calls_foreign", "CallCallsForeign");
  const wren::Handle call = vm.method("call(_)");

  vm.ensureSlots(2);
  vm.set(0, apiClass);
  vm.set(1, "parameter");

  printf("slots before %d\n", vm.slotCount());
  const wren::Result result = vm.call(call);

  // We should have a single slot count for the return.
  printf("slots after %d\n", vm.slotCount());
  return result ? 0 : 1;
}
