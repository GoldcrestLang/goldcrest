#include <cstdio>
#include <cstring>

#include "error.h"

static void runtimeError(wren::Vm& vm)
{
  vm.ensureSlots(1);
  vm.set(0, "Error!");
  vm.abortFiber(0);
}

wren::ForeignMethod errorBindMethod(std::string_view signature)
{
  if (signature == "static Error.runtimeError") return runtimeError;

  return nullptr;
}
