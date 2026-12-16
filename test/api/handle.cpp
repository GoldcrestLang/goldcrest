#include <cstring>

#include "handle.h"

// Only in between the two calls: it must not outlive the VM.
static goldcrest::Handle handle;

static void setValue(goldcrest::Vm& vm)
{
  handle = vm.get<goldcrest::Handle>(1);
}

static void getValue(goldcrest::Vm& vm)
{
  vm.set(0, handle);
  handle.reset();
}

goldcrest::ForeignMethod handleBindMethod(std::string_view signature)
{
  if (signature == "static Handle.value=(_)") return setValue;
  if (signature == "static Handle.value") return getValue;

  return nullptr;
}
