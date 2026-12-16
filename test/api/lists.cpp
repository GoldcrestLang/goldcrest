#include <cstring>

#include "lists.h"

static void newList(goldcrest::Vm& vm)
{
  vm.setNewList(0);
}

// Helper function to store a double in a slot then insert it into the list at
// slot zero.
static void insertNumber(goldcrest::Vm& vm, int index, double value)
{
  vm.set(1, value);
  vm.insertInList(0, index, 1);
}

// Helper function to append a double in a slot then insert it into the list at
// slot zero.
static void appendNumber(goldcrest::Vm& vm, double value)
{
  vm.set(1, value);
  vm.insertInList(0, -1, 1);
}

static void insert(goldcrest::Vm& vm)
{
  vm.setNewList(0);

  vm.ensureSlots(2);

  // Appending.
  insertNumber(vm, 0, 1.0);
  insertNumber(vm, 1, 2.0);
  insertNumber(vm, 2, 3.0);

  // Inserting.
  insertNumber(vm, 0, 4.0);
  insertNumber(vm, 1, 5.0);
  insertNumber(vm, 2, 6.0);

  // Negative indexes.
  insertNumber(vm, -1, 7.0);
  insertNumber(vm, -2, 8.0);
  insertNumber(vm, -3, 9.0);
}

static void get(goldcrest::Vm& vm)
{
  int listSlot = 1;
  int index = (int)vm.get<double>(2);

  vm.getListElement(listSlot, index, 0);
}

static void set(goldcrest::Vm& vm)
{
  vm.setNewList(0);

  vm.ensureSlots(2);

  appendNumber(vm, 1.0);
  appendNumber(vm, 2.0);
  appendNumber(vm, 3.0);
  appendNumber(vm, 4.0);
  
  //list[2] = 33
  vm.set(1, 33);
  vm.setListElement(0, 2, 1);

  //list[-1] = 44
  vm.set(1, 44);
  vm.setListElement(0, -1, 1);
}

goldcrest::ForeignMethod listsBindMethod(std::string_view signature)
{
  if (signature == "static Lists.newList()") return newList;
  if (signature == "static Lists.insert()") return insert;
  if (signature == "static Lists.set()") return set;
  if (signature == "static Lists.get(_,_)") return get;

  return nullptr;
}
