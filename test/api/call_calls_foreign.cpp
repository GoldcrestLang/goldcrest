#include <cstdio>
#include <cstring>

#include "goldcrest.hpp"

static void api(goldcrest::Vm& vm) {
  // Grow the slot array. This should trigger the stack to be moved.
  vm.ensureSlots(10);
  vm.setNewList(0);

  for (int i = 1; i < 10; i++)
  {
    vm.set(i, i);
    vm.insertInList(0, -1, i);
  }
}

goldcrest::ForeignMethod callCallsForeignBindMethod(std::string_view signature)
{
  if (signature == "static CallCallsForeign.api()") return api;

  return nullptr;
}

int callCallsForeignRunTests(goldcrest::Vm& vm)
{
  const goldcrest::Handle apiClass =
      vm.variable("./test/api/call_calls_foreign", "CallCallsForeign");
  const goldcrest::Handle call = vm.method("call(_)");

  vm.ensureSlots(2);
  vm.set(0, apiClass);
  vm.set(1, "parameter");

  printf("slots before %d\n", vm.slotCount());
  const goldcrest::Result result = vm.call(call);

  // We should have a single slot count for the return.
  printf("slots after %d\n", vm.slotCount());
  return result ? 0 : 1;
}
