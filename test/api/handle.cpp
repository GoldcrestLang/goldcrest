#include <cstring>

#include "handle.h"

// Only in between the two calls: it must not outlive the VM.
static wren::Handle handle;

static void setValue(wren::Vm& vm)
{
  handle = vm.get<wren::Handle>(1);
}

static void getValue(wren::Vm& vm)
{
  vm.set(0, handle);
  handle.reset();
}

wren::ForeignMethod handleBindMethod(std::string_view signature)
{
  if (signature == "static Handle.value=(_)") return setValue;
  if (signature == "static Handle.value") return getValue;

  return nullptr;
}
