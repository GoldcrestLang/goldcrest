#include <cstdlib>

#include "user_data.h"

struct Host
{
  int allocations = 0;
};

static void* countAllocations(void* memory, size_t newSize, void* host)
{
  static_cast<Host*>(host)->allocations++;

  if (newSize == 0)
  {
    free(memory);
    return nullptr;
  }

  return realloc(memory, newSize);
}

static void test(goldcrest::Vm& vm)
{
  Host host;
  goldcrest::Options options;

  // Should default to nullptr.
  bool correct = options.host == nullptr;

  options.reallocate = countAllocations;
  options.host = &host;
  goldcrest::Vm otherVM(options);

  // Should be able to get it, and the allocations have it.
  correct = correct && &otherVM.host<Host>() == &host && host.allocations > 0;
  vm.set(0, correct);
}

goldcrest::ForeignMethod userDataBindMethod(std::string_view signature)
{
  if (signature == "static UserData.test") return test;

  return nullptr;
}
