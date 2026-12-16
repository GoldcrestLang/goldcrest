#include <cstdio>
#include <cstring>

#include "slots.h"

static void noSet(goldcrest::Vm& vm)
{
  // Do nothing.
}

static void getSlots(goldcrest::Vm& vm)
{
  bool result = true;
  if (vm.get<bool>(1) != true) result = false;

  if (vm.get<std::string_view>(2) != std::string_view("by\0te", 5)) result = false;

  if (vm.get<double>(3) != 1.5) result = false;
  if (vm.get<std::string_view>(4) != "str") result = false;

  const goldcrest::Handle handle = vm.get<goldcrest::Handle>(5);

  if (result)
  {
    // Otherwise, return the value so we can tell if we captured it correctly.
    vm.set(0, handle);
  }
  else
  {
    // If anything failed, return false.
    vm.set(0, false);
  }
}

static void setSlots(goldcrest::Vm& vm)
{
  const goldcrest::Handle handle = vm.get<goldcrest::Handle>(1);

  vm.set(1, true);
  vm.set(2, std::string_view("by\0te", 5));
  vm.set(3, 1.5);
  vm.set(4, "str");
  vm.set(5, nullptr);

  // Read the slots back to make sure they were set correctly.

  bool result = true;
  if (vm.get<bool>(1) != true) result = false;

  if (vm.get<std::string_view>(2) != std::string_view("by\0te", 5)) result = false;

  if (vm.get<double>(3) != 1.5) result = false;
  if (vm.get<std::string_view>(4) != "str") result = false;

  if (vm.type(5) != goldcrest::Type::Null) result = false;

  if (result)
  {
    // Move the value into the return position.
    vm.set(0, handle);
  }
  else
  {
    // If anything failed, return false.
    vm.set(0, false);
  }
}

static void slotTypes(goldcrest::Vm& vm)
{
  bool result =
      vm.type(1) == goldcrest::Type::Bool &&
      vm.type(2) == goldcrest::Type::Foreign &&
      vm.type(3) == goldcrest::Type::List &&
      vm.type(4) == goldcrest::Type::Map &&
      vm.type(5) == goldcrest::Type::Null &&
      vm.type(6) == goldcrest::Type::Num &&
      vm.type(7) == goldcrest::Type::String &&
      vm.type(8) == goldcrest::Type::Unknown;

  vm.set(0, result);
}

static void ensure(goldcrest::Vm& vm)
{
  int before = vm.slotCount();

  vm.ensureSlots(20);

  int after = vm.slotCount();

  // Use the slots to make sure they're available.
  for (int i = 0; i < 20; i++)
  {
    vm.set(i, i);
  }

  int sum = 0;

  for (int i = 0; i < 20; i++)
  {
    sum += (int)vm.get<double>(i);
  }

  char result[100];
  sprintf(result, "%d -> %d (%d)", before, after, sum);
  vm.set(0, result);
}

static void ensureOutsideForeign(goldcrest::Vm& vm)
{
  // To test the behavior outside of a foreign method (which we're currently
  // in), create a new separate VM.
  goldcrest::Vm otherVM;

  int before = otherVM.slotCount();

  otherVM.ensureSlots(20);

  int after = otherVM.slotCount();

  // Use the slots to make sure they're available.
  for (int i = 0; i < 20; i++)
  {
    otherVM.set(i, i);
  }

  int sum = 0;

  for (int i = 0; i < 20; i++)
  {
    sum += (int)otherVM.get<double>(i);
  }

  char result[100];
  sprintf(result, "%d -> %d (%d)", before, after, sum);
  vm.set(0, result);
}

static void foreignClassAllocate(goldcrest::Vm& vm)
{
  vm.setNewForeign(0, 0, 4);
}

static void getListCount(goldcrest::Vm& vm)
{
  vm.set(0, vm.listCount(1));
}

static void getListElement(goldcrest::Vm& vm)
{
  int index = (int)vm.get<double>(2);
  vm.getListElement(1, index, 0);
}

static void getMapValue(goldcrest::Vm& vm)
{
  vm.getMapValue(1, 2, 0);
}

static void roomyAllocate(goldcrest::Vm& vm)
{
  vm.ensureSlots(20);
  vm.setNewForeign(0, 0, 4);
}

goldcrest::ForeignMethod slotsBindMethod(std::string_view signature)
{
  if (signature == "static Slots.noSet") return noSet;
  if (signature == "static Slots.getSlots(_,_,_,_,_)") return getSlots;
  if (signature == "static Slots.setSlots(_,_,_,_,_)") return setSlots;
  if (signature == "static Slots.slotTypes(_,_,_,_,_,_,_,_)") return slotTypes;
  if (signature == "static Slots.ensure()") return ensure;
  if (signature == "static Slots.ensureOutsideForeign()") return ensureOutsideForeign;
  if (signature == "static Slots.getListCount(_)") return getListCount;
  if (signature == "static Slots.getListElement(_,_)") return getListElement;
  if (signature == "static Slots.getMapValue(_,_)") return getMapValue;

  return nullptr;
}

goldcrest::ForeignClass slotsBindClass(std::string_view className)
{
  return {.allocate = className == "Roomy" ? roomyAllocate
                                           : foreignClassAllocate};
}
