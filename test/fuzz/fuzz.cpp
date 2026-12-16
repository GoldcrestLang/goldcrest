// Runs whatever source a fuzzer comes up with: the compiler and the VM have to get
// through it, and free all of their memory.
//
//     cmake -S . -B build/fuzz -DCMAKE_CXX_COMPILER=afl-clang-fast++ -DGOLDCREST_FUZZER=ON
//     cmake --build build/fuzz
//     python3 util/fuzz.py build/fuzz/goldcrest_fuzz
//
// This is for AFL++. Built with clang++ it is a fuzzer of its own, with libFuzzer,
// and gives longer traces for what either of them has found.

#include <csetjmp>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>

#include "goldcrest.hpp"

// A script gets this much, and is given up after that.
static constexpr std::size_t MAX_MEMORY = 64 * 1024 * 1024;
static constexpr auto MAX_TIME = std::chrono::milliseconds(100);

// What the running VM has allocated.
static std::unordered_map<void*, std::size_t> allocations;
static std::size_t inUse = 0;

// Where a script that takes too much is left for. There is no way to make an
// allocation fail, so nothing of the VM is cleaned up then: its memory is taken
// away from it.
static std::jmp_buf givenUp;

static void* reallocate(void* memory, std::size_t size, void*)
{
  if (memory != nullptr)
  {
    const auto found = allocations.find(memory);
    if (found == allocations.end())
    {
      std::fprintf(stderr, "Memory is freed that was not allocated.\n");
      std::abort();
    }
    inUse -= found->second;
    allocations.erase(found);
  }

  if (size == 0)
  {
    std::free(memory);
    return nullptr;
  }

  if (inUse + size > MAX_MEMORY)
  {
    std::free(memory);
    std::longjmp(givenUp, 1);
  }

  memory = std::realloc(memory, size);
  allocations[memory] = size;
  inUse += size;
  return memory;
}

// The host -------------------------------------------------------------------

static double add(double a, double b) { return a + b; }
static std::string twice(std::string_view text)
{
  return std::string(text.substr(0, 1000)) + std::string(text.substr(0, 1000));
}
static std::optional<double> first(goldcrest::List list)
{
  return list.size() > 0 ? list.at<double>(0) : std::nullopt;
}

static constexpr goldcrest::Binding kHost[] = {
    goldcrest::method<"add", add>(),
    goldcrest::method<"twice", twice>(),
    goldcrest::method<"first", first>(),
};

// A foreign method of any signature.
static void lastArgument(goldcrest::Vm& vm)
{
  const int count = vm.slotCount();
  vm.ensureSlots(count + 3);
  vm.setNewList(count);
  for (int i = 0; i < count; i++) vm.insertInList(count, -1, i);
  vm.getListElement(count, -1, 0);
}

static void allocate(goldcrest::Vm& vm) { vm.emplace<double>(0, 0, 1.0); }

// With [stress], garbage is collected on every allocation. That is slow, but shows
// what is not protected from it.
static goldcrest::Options makeOptions(bool stress)
{
  goldcrest::Options options;
  options.reallocate = reallocate;
  options.initialHeapSize = 256 * 1024;
  options.minHeapSize = stress ? 0 : 64 * 1024;
  options.heapGrowthPercent = stress ? 0 : 50;

  options.write = [](std::string_view) {};
  options.error = [](const goldcrest::Error&) {};
  options.load = [](std::string_view name) -> std::optional<std::string>
  {
    if (name == "broken") return "class {";
    if (name.size() > 1) return std::nullopt;
    return "class A {\n construct new() {}\n static f(x) { x }\n}\nvar B = [1]\n";
  };
  options.interrupt = [](goldcrest::Clock::duration running)
      -> std::optional<std::string>
  {
    // A script can catch the error and go on.
    if (running > 5 * MAX_TIME) std::longjmp(givenUp, 1);
    if (running > MAX_TIME) return "Too long.";
    return std::nullopt;
  };

  options.foreignMethod = [](std::string_view, std::string_view, bool,
                             std::string_view) { return lastArgument; };
  options.foreignClass = [](std::string_view, std::string_view)
  {
    return goldcrest::ForeignClass{.allocate = allocate,
                                 .finalize = [](void*) {}};
  };
  options.bind("main", "Host", kHost);
  return options;
}

static void run(const std::string& source)
{
  static const goldcrest::Options usual = makeOptions(false);
  static const goldcrest::Options stress = makeOptions(true);

  // The same for the same source, to see a crash again.
  const bool isStressed = std::hash<std::string>()(source) % 8 == 0;
  goldcrest::Vm vm(isStressed ? stress : usual);
  if (isStressed) vm.collectGarbage();

  // What comes after an error is in a VM that has seen one.
  static_cast<void>(vm.interpret("main", source));
  static_cast<void>(vm.interpret("main", "System.gc()\nSystem.print(1..2)"));
}

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size)
{
  static std::string source;
  source.assign(reinterpret_cast<const char*>(data), size);

  if (setjmp(givenUp) != 0)
  {
    for (const auto& [memory, unused] : allocations) std::free(memory);
    allocations.clear();
    inUse = 0;
    return 0;
  }

  run(source);
  if (!allocations.empty())
  {
    std::fprintf(stderr, "%zu allocations are left.\n", allocations.size());
    std::abort();
  }
  return 0;
}
