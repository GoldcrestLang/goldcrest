#include <cstring>
#include <ctime>

#include "benchmark.h"

static void arguments(goldcrest::Vm& vm)
{
  double result = 0;

  result += vm.get<double>(1);
  result += vm.get<double>(2);
  result += vm.get<double>(3);
  result += vm.get<double>(4);

  vm.set(0, result);
}

const char* testScript =
"class Test {\n"
"  static method(a, b, c, d) { a + b + c + d }\n"
"}\n";

static void call(goldcrest::Vm& vm)
{
  int iterations = (int)vm.get<double>(1);

  // Since the VM is not re-entrant, we can't call from within this foreign
  // method. Instead, make a new VM to run the call test in.
  goldcrest::Vm otherVM;

  if (!otherVM.interpret("main", testScript))
  {
    vm.set(0, false);
    return;
  }

  const goldcrest::Handle method = otherVM.method("method(_,_,_,_)");
  const goldcrest::Handle testClass = otherVM.variable("main", "Test");

  double startTime = (double)clock() / CLOCKS_PER_SEC;

  double result = 0;
  for (int i = 0; i < iterations; i++)
  {
    otherVM.ensureSlots(5);
    otherVM.set(0, testClass);
    otherVM.set(1, 1.0);
    otherVM.set(2, 2.0);
    otherVM.set(3, 3.0);
    otherVM.set(4, 4.0);

    if (!otherVM.call(method)) break;

    result += otherVM.get<double>(0);
  }

  double elapsed = (double)clock() / CLOCKS_PER_SEC - startTime;

  if (result == (1.0 + 2.0 + 3.0 + 4.0) * iterations)
  {
    vm.set(0, elapsed);
  }
  else
  {
    // Got the wrong result.
    vm.set(0, false);
  }
}

goldcrest::ForeignMethod benchmarkBindMethod(std::string_view signature)
{
  if (signature == "static Benchmark.arguments(_,_,_,_)") return arguments;
  if (signature == "static Benchmark.call(_)") return call;

  return nullptr;
}
