#include <cstring>

#include "maps.h"

static void newMap(wren::Vm& vm)
{
  vm.setNewMap(0);
}

static void invalidInsert(wren::Vm& vm)
{
  vm.setNewMap(0);
  
  vm.ensureSlots(3);
  // Foreign Class is in slot 1
  vm.set(2, "England");
  vm.setMapValue(0, 1, 2); // expect this to cause errors
}

static void insert(wren::Vm& vm)
{
  vm.setNewMap(0);
  
  vm.ensureSlots(3);

  // Insert String
  vm.set(1, "England");
  vm.set(2, "London");
  vm.setMapValue(0, 1, 2);

  // Insert Double
  vm.set(1, 1.0);
  vm.set(2, 42.0);
  vm.setMapValue(0, 1, 2);

  // Insert Boolean
  vm.set(1, false);
  vm.set(2, true);
  vm.setMapValue(0, 1, 2);

  // Insert Null
  vm.set(1, nullptr);
  vm.set(2, nullptr);
  vm.setMapValue(0, 1, 2);

  // Insert List
  vm.set(1, "Empty");
  vm.setNewList(2);
  vm.setMapValue(0, 1, 2);
}

static void removeKey(wren::Vm& vm)
{
  vm.ensureSlots(3);

  vm.set(2, "key");
  vm.removeMapValue(1, 2, 0);
}

static void countWren(wren::Vm& vm)
{
  int count = vm.mapCount(1);
  vm.set(0, count);
}

static void countAPI(wren::Vm& vm)
{
  insert(vm);
  int count = vm.mapCount(0);
  vm.set(0, count);
}

static void containsWren(wren::Vm& vm)
{
  bool result = vm.mapContainsKey(1, 2);
  vm.set(0, result);
}


static void containsAPI(wren::Vm& vm)
{
  insert(vm);
  
  vm.ensureSlots(1);
  vm.set(1, "England");

  bool result = vm.mapContainsKey(0, 1);
  vm.set(0, result);
}

static void containsAPIFalse(wren::Vm& vm)
{
  insert(vm);

  vm.ensureSlots(1);
  vm.set(1, "DefinitelyNotARealKey");

  bool result = vm.mapContainsKey(0, 1);
  vm.set(0, result);
}


wren::ForeignMethod mapsBindMethod(std::string_view signature)
{
  if (signature == "static Maps.newMap()") return newMap;
  if (signature == "static Maps.insert()") return insert;
  if (signature == "static Maps.remove(_)") return removeKey;
  if (signature == "static Maps.count(_)") return countWren;
  if (signature == "static Maps.count()") return countAPI;
  if (signature == "static Maps.contains()") return containsAPI;
  if (signature == "static Maps.containsFalse()") return containsAPIFalse;
  if (signature == "static Maps.contains(_,_)") return containsWren;
  if (signature == "static Maps.invalidInsert(_)") return invalidInsert;

  return nullptr;
}
