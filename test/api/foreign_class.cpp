#include <cstdio>
#include <cstring>

#include "foreign_class.h"

static int finalized = 0;

static void apiFinalized(goldcrest::Vm& vm)
{
  vm.set(0, finalized);
}

static void counterAllocate(goldcrest::Vm& vm)
{
  vm.emplace<double>(0, 0) = 0;
}

static void counterIncrement(goldcrest::Vm& vm)
{
  vm.foreign<double>(0) += vm.get<double>(1);
}

static void counterValue(goldcrest::Vm& vm)
{
  vm.set(0, vm.foreign<double>(0));
}

static void pointAllocate(goldcrest::Vm& vm)
{
  double* coordinates = static_cast<double*>(
      vm.setNewForeign(0, 0, sizeof(double[3])));

  // This gets called by both constructors, so sniff the slot count to see
  // which one was invoked.
  if (vm.slotCount() == 1)
  {
    coordinates[0] = 0.0;
    coordinates[1] = 0.0;
    coordinates[2] = 0.0;
  }
  else
  {
    coordinates[0] = vm.get<double>(1);
    coordinates[1] = vm.get<double>(2);
    coordinates[2] = vm.get<double>(3);
  }
}

static void pointTranslate(goldcrest::Vm& vm)
{
  double* coordinates = &vm.foreign<double>(0);
  coordinates[0] += vm.get<double>(1);
  coordinates[1] += vm.get<double>(2);
  coordinates[2] += vm.get<double>(3);
}

static void pointToString(goldcrest::Vm& vm)
{
  double* coordinates = &vm.foreign<double>(0);
  char result[100];
  sprintf(result, "(%g, %g, %g)",
      coordinates[0], coordinates[1], coordinates[2]);
  vm.set(0, result);
}

static void resourceAllocate(goldcrest::Vm& vm)
{
  vm.emplace<int>(0, 0) = 123;
}

static void resourceFinalize(void* data)
{
  // Make sure we get the right data back.
  int* value = (int*)data;
  if (*value != 123) exit(1);

  finalized++;
}

static void badClassAllocate(goldcrest::Vm& vm)
{
  vm.abortFiber("Something went wrong");
}

goldcrest::ForeignMethod foreignClassBindMethod(std::string_view signature)
{
  if (signature == "static ForeignClass.finalized") return apiFinalized;
  if (signature == "Counter.increment(_)") return counterIncrement;
  if (signature == "Counter.value") return counterValue;
  if (signature == "Point.translate(_,_,_)") return pointTranslate;
  if (signature == "Point.toString") return pointToString;

  return nullptr;
}

goldcrest::ForeignClass foreignClassBindClass(std::string_view className)
{
  if (className == "Counter") return {.allocate = counterAllocate};
  if (className == "Point") return {.allocate = pointAllocate};
  if (className == "Resource")
  {
    return {.allocate = resourceAllocate, .finalize = resourceFinalize};
  }

  if (className == "BadClass") return {.allocate = badClassAllocate};

  return {};
}
