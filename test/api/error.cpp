#include <cstdio>
#include <cstring>

#include "error.h"

static void runtimeError(goldcrest::Vm& vm)
{
  vm.ensureSlots(1);
  vm.set(0, "Error!");
  vm.abortFiber(0);
}

goldcrest::ForeignMethod errorBindMethod(std::string_view signature)
{
  if (signature == "static Error.runtimeError") return runtimeError;

  return nullptr;
}
