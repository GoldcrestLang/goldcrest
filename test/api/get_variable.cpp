#include <cstring>

#include "get_variable.h"

static void beforeDefined(wren::Vm& vm)
{
  vm.getVariable("./test/api/get_variable", "A", 0);
}

static void afterDefined(wren::Vm& vm)
{
  vm.getVariable("./test/api/get_variable", "A", 0);
}

static void afterAssigned(wren::Vm& vm)
{
  vm.getVariable("./test/api/get_variable", "A", 0);
}

static void otherSlot(wren::Vm& vm)
{
  vm.ensureSlots(3);
  vm.getVariable("./test/api/get_variable", "B", 2);

  // Move it into return position.
  const std::string_view string = vm.get<std::string_view>(2);
  vm.set(0, string);
}

static void otherModule(wren::Vm& vm)
{
  vm.getVariable("./test/api/get_variable_module", "Variable", 0);
}

static void hasVariable(wren::Vm& vm)
{
  const std::string_view module = vm.get<std::string_view>(1);
  const std::string_view variable = vm.get<std::string_view>(2);

  bool result = vm.hasVariable(module, variable);
  vm.ensureSlots(1);
  vm.set(0, result);
}

static void hasModule(wren::Vm& vm)
{
  const std::string_view module = vm.get<std::string_view>(1);

  bool result = vm.hasModule(module);
  vm.ensureSlots(1);
  vm.set(0, result);
}

wren::ForeignMethod getVariableBindMethod(std::string_view signature)
{
  if (signature == "static GetVariable.beforeDefined()") return beforeDefined;
  if (signature == "static GetVariable.afterDefined()") return afterDefined;
  if (signature == "static GetVariable.afterAssigned()") return afterAssigned;
  if (signature == "static GetVariable.otherSlot()") return otherSlot;
  if (signature == "static GetVariable.otherModule()") return otherModule;
  
  if (signature == "static Has.variable(_,_)") return hasVariable;
  if (signature == "static Has.module(_)") return hasModule;

  return nullptr;
}
