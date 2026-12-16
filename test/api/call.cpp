#include <cstdio>
#include <cstring>

#include "call.h"

int callRunTests(goldcrest::Vm& vm)
{
  const goldcrest::Handle callClass = vm.variable("./test/api/call", "Call");

  const goldcrest::Handle noParams = vm.method("noParams");
  const goldcrest::Handle zero = vm.method("zero()");
  const goldcrest::Handle one = vm.method("one(_)");
  const goldcrest::Handle two = vm.method("two(_,_)");
  const goldcrest::Handle unary = vm.method("-");
  const goldcrest::Handle binary = vm.method("-(_)");
  const goldcrest::Handle subscript = vm.method("[_,_]");
  const goldcrest::Handle subscriptSet = vm.method("[_,_]=(_)");

  bool ok = true;
  const auto run = [&](const goldcrest::Handle& method, const auto&... args)
  {
    ok = vm.call(callClass, method, args...) && ok;
  };

  // Different arity.
  run(noParams);
  run(zero);
  run(one, 1.0);
  run(two, 1.0, 2.0);

  // Operators.
  run(unary);
  run(binary, 1.0);
  run(subscript, 1.0, 2.0);
  run(subscriptSet, 1.0, 2.0, 3.0);

  // Returning a value.
  const goldcrest::Handle getValue = vm.method("getValue()");
  run(getValue);
  printf("slots after call: %d\n", vm.slotCount());
  const goldcrest::Handle value = vm.get<goldcrest::Handle>(0);

  // Different argument types.
  run(two, true, false);
  run(two, 1.2, 3.4);
  run(two, "string", "another");
  run(two, nullptr, value);

  // Truncate a string, or allow null bytes.
  run(two, std::string_view("string", 3),
      std::string_view("b\0y\0t\0e", 7));

  // Call ignores with extra temporary slots on stack.
  vm.ensureSlots(10);
  vm.set(0, callClass);
  for (int i = 1; i < 10; i++)
  {
    vm.set(i, i * 0.1);
  }
  ok = vm.call(one) && ok;

  return ok ? 0 : 1;
}
