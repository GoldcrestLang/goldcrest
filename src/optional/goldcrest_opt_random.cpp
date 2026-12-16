#include "goldcrest_opt_random.h"

#if GOLDCREST_OPT_RANDOM

#include <cstdlib>
#include <ctime>

#include "goldcrest_vm.h"

#include "goldcrest_opt_random.crest.inc"

// Implements the well equidistributed long-period linear PRNG (WELL512a).
//
// https://en.wikipedia.org/wiki/Well_equidistributed_long-period_linear
struct Well512
{
  uint32_t state[16] = {};
  uint32_t index = 0;
};

// Code from: http://www.lomont.org/Math/Papers/2008/Lomont_PRNG_2008.pdf
static uint32_t advanceState(Well512& well)
{
  uint32_t a, b, c, d;
  a = well.state[well.index];
  c = well.state[(well.index + 13) & 15];
  b =  a ^ c ^ (a << 16) ^ (c << 15);
  c = well.state[(well.index + 9) & 15];
  c ^= (c >> 11);
  a = well.state[well.index] = b ^ c;
  d = a ^ ((a << 5) & 0xda442d24U);

  well.index = (well.index + 15) & 15;
  a = well.state[well.index];
  well.state[well.index] = a ^ b ^ d ^ (a << 2) ^ (b << 18) ^ (c << 28);
  return well.state[well.index];
}

static void allocate(goldcrest::Vm& vm)
{
  vm.emplace<Well512>(0, 0);
}

static void seed0(goldcrest::Vm& vm)
{
  Well512& well = vm.foreign<Well512>(0);

  srand((uint32_t)time(nullptr));
  for (int i = 0; i < 16; i++)
  {
    well.state[i] = rand();
  }
}

static void seed1(goldcrest::Vm& vm)
{
  Well512& well = vm.foreign<Well512>(0);

  srand(toBits(vm.get<double>(1)));
  for (int i = 0; i < 16; i++)
  {
    well.state[i] = rand();
  }
}

static void seed16(goldcrest::Vm& vm)
{
  Well512& well = vm.foreign<Well512>(0);

  for (int i = 0; i < 16; i++)
  {
    well.state[i] = toBits(vm.get<double>(i + 1));
  }
}

static void nextFloat(goldcrest::Vm& vm)
{
  Well512& well = vm.foreign<Well512>(0);

  // A double has 53 bits of precision in its mantissa, and we'd like to take
  // full advantage of that, so we need 53 bits of random source data.

  // First, start with 32 random bits, shifted to the left 21 bits.
  double result = (double)advanceState(well) * (1 << 21);

  // Then add another 21 random bits.
  result += (double)(advanceState(well) & ((1 << 21) - 1));

  // Now we have a number from 0 - (2^53). Divide be the range to get a double
  // from 0 to 1.0 (half-inclusive).
  result /= 9007199254740992.0;

  vm.set(0, result);
}

static void nextInt(goldcrest::Vm& vm)
{
  Well512& well = vm.foreign<Well512>(0);

  vm.set(0, advanceState(well));
}

const char* goldcrestRandomSource() { return randomModuleSource; }

goldcrest::ForeignClass goldcrestRandomForeignClass()
{
  return {.allocate = allocate};
}

goldcrest::ForeignMethod goldcrestRandomForeignMethod(std::string_view signature)
{
  if (signature == "seed_()") return seed0;
  if (signature == "seed_(_)") return seed1;
  if (signature == "seed_(_,_,_,_,_,_,_,_,_,_,_,_,_,_,_,_)") return seed16;
  if (signature == "float()") return nextFloat;
  if (signature == "int()") return nextInt;

  ASSERT(false, "Unknown method.");
  return nullptr;
}

#endif
