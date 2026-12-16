// goldcrest.hpp: calls into Goldcrest and their answers, C++ functions that a
// script calls, the callbacks, where the running script is, and the memory of a
// VM.

#include <array>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <map>
#include <optional>
#include <ranges>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "goldcrest.hpp"

static int failures = 0;

// [ok] is a bool or a goldcrest::Result.
static void check(const auto& ok, const char* what)
{
  if (ok) return;
  failures++;
  fprintf(stderr, "goldcrest_hpp: %s\n", what);
}

struct At
{
  std::string module;
  std::string function;
  int line;

  bool operator==(const At&) const = default;
};

struct Host
{
  goldcrest::Vm* vm = nullptr;
  int calls = 0;
  std::string printed;
  std::vector<std::string> errors;
  std::vector<std::optional<int>> numbers;
  std::vector<std::string> strings;
  std::vector<At> stack;
  goldcrest::Handle kept;
};

// Bound functions -------------------------------------------------------------

static int count(Host& host) { return ++host.calls; }
static double add(double a, float b) { return a + static_cast<double>(b); }
static int whole(Host& host, int n) { return host.calls++, n; }
static std::uint32_t tag(std::uint32_t n) { return n; }
static bool negate(bool b) { return !b; }
static std::string greet(std::string_view name)
{
  return "hi " + std::string(name);
}
static int length(std::string_view text)
{
  return static_cast<int>(text.size());
}
static double orSeven(std::optional<double> n) { return n.value_or(7.0); }
static std::optional<int> positive(int n)
{
  return n > 0 ? std::optional(n) : std::nullopt;
}
static void nothing(Host& host) { host.calls++; }
static std::array<const char*, 2> names() { return {"a", "b"}; }
static auto squares()
{
  return std::views::iota(1, 4) |
         std::views::transform([](int n) { return n * n; });
}
static std::vector<std::vector<int>> nested() { return {{1}, {}, {2, 3}}; }
static std::expected<std::string, std::string> half(int n)
{
  if (n % 2 != 0) return std::unexpected("odd: " + std::to_string(n));
  return std::to_string(n / 2);
}
static std::expected<void, std::string> isOk(bool ok)
{
  if (!ok) return std::unexpected("not ok");
  return {};
}
static int throws() { throw std::runtime_error("thrown"); }
static double sum(goldcrest::List a, goldcrest::List b)
{
  double total = 0.0;
  for (int i = 0; i < a.size(); i++) total += a.at<double>(i).value_or(0.0);
  for (int i = 0; i < b.size(); i++) total += b.at<double>(i).value_or(0.0);
  return total;
}
static void keep(Host& host, goldcrest::Handle value)
{
  host.kept = std::move(value);
}
static void readAll(Host& host, goldcrest::List list)
{
  for (int i = 0; i < list.size(); i++)
  {
    host.numbers.push_back(list.at<int>(i));
    if (const auto text = list.at<std::string_view>(i))
    {
      host.strings.emplace_back(*text);
    }
  }
}
static void where(Host& host)
{
  host.stack.clear();
  for (const goldcrest::Frame& frame : host.vm->frames())
  {
    host.stack.push_back(
        {std::string(frame.module), std::string(frame.function), frame.line});
  }
}
// One that reads its slots itself.
static void raw(goldcrest::Vm& vm)
{
  vm.set(0, vm.host<Host>().calls + vm.slotCount());
}

using goldcrest::getter;
using goldcrest::method;

static constexpr goldcrest::Binding kMethods[] = {
    getter<"count", count>(),
    method<"add", add>(),
    method<"whole", whole>(),
    method<"tag", tag>(),
    method<"negate", negate>(),
    method<"greet", greet>(),
    method<"length", length>(),
    method<"orSeven", orSeven>(),
    method<"positive", positive>(),
    method<"nothing", nothing>(),
    getter<"names", names>(),
    getter<"squares", squares>(),
    getter<"nested", nested>(),
    method<"half", half>(),
    method<"isOk", isOk>(),
    method<"throws", throws>(),
    method<"sum", sum>(),
    method<"keep", keep>(),
    {"raw(_,_)", raw},
};

static constexpr goldcrest::Binding kLib[] = {
    method<"read", readAll>(),
    method<"where", where>(),
};

// The signatures are made at compile time.
static_assert(std::string_view(getter<"count", count>().signature) == "count");
static_assert(std::string_view(method<"nothing", nothing>().signature) ==
              "nothing()");
static_assert(std::string_view(method<"whole", whole>().signature) ==
              "whole(_)");
static_assert(std::string_view(method<"add", add>().signature) == "add(_,_)");

// Scripts ---------------------------------------------------------------------

static constexpr const char* kBindScript = R"goldcrest(
class T {
  foreign static count
  foreign static add(a, b)
  foreign static whole(n)
  foreign static tag(n)
  foreign static negate(b)
  foreign static greet(name)
  foreign static length(text)
  foreign static orSeven(n)
  foreign static positive(n)
  foreign static nothing()
  foreign static names
  foreign static squares
  foreign static nested
  foreign static half(n)
  foreign static isOk(ok)
  foreign static throws()
  foreign static sum(a, b)
  foreign static keep(value)
  foreign static raw(a, b)
}
var same = Fn.new {|what, got, expected|
  if (got.toString != expected.toString) System.print("%(what): %(got), expected %(expected)")
}
var aborts = Fn.new {|fn, message|
  var error = Fiber.new(fn).try()
  if (error != message) System.print("got '%(error)', expected '%(message)'")
}

same.call("a getter with the host", T.count, 1)
same.call("numbers", T.add(1.5, 2), 3.5)
same.call("a fraction is dropped", T.whole(-2.7), -2)
same.call("the top of an unsigned", T.tag(4294967295), 4294967295)
same.call("a bool", T.negate(false), true)
same.call("a string", T.greet("Ada"), "hi Ada")
same.call("a string with a zero byte", T.length("a\0b"), 3)
same.call("null for an optional", T.orSeven(null), 7)
same.call("a value for an optional", T.orSeven(2), 2)
same.call("an optional back", [T.positive(2), T.positive(-2)], [2, null])
same.call("void", T.nothing(), null)
same.call("a list of strings", T.names, ["a", "b"])
same.call("a view", T.squares, [1, 4, 9])
same.call("lists in a list", T.nested, [[1], [], [2, 3]])
same.call("an expected value", T.half(8), "4")
same.call("an expected void", T.isOk(true), null)
same.call("two lists in", T.sum([1, 2, "x"], [3.5]), 6.5)
same.call("a method that reads its slots", T.raw(1, 2), 6)
T.keep(["kept"])

aborts.call(Fn.new { T.half(3) }, "odd: 3")
aborts.call(Fn.new { T.isOk(false) }, "not ok")
aborts.call(Fn.new { T.throws() }, "throws: thrown")
aborts.call(Fn.new { T.add(1, "2") }, "add: argument 2 must be a number")
aborts.call(Fn.new { T.add(0/0, 1) }, "add: argument 1 must be a number")
aborts.call(Fn.new { T.negate(1) }, "negate: argument 1 must be a bool")
aborts.call(Fn.new { T.greet(null) }, "greet: argument 1 must be a string")
aborts.call(Fn.new { T.sum([], 1) }, "sum: argument 2 must be a list")
aborts.call(Fn.new { T.orSeven("x") }, "orSeven: argument 1 must be a number")
aborts.call(Fn.new { T.tag(-1) }, "tag: argument 1 must be a number")
aborts.call(Fn.new { T.tag(4294967296) }, "tag: argument 1 must be a number")
var calls = T.count
aborts.call(Fn.new { T.whole(1/0) }, "whole: argument 1 must be a number")
same.call("a refused call is not made", T.count, calls + 1)
)goldcrest";

static constexpr const char* kLibSource = R"goldcrest(class Lib {
  foreign static where()
  foreign static read(list)
  static twice() {
    where()
    where()
  }
}
)goldcrest";

static constexpr const char* kMidSource = R"goldcrest(import "lib" for Lib
class Mid {
  static go() {
    [1].each {|n|
      Lib.twice()
    }
  }
}
)goldcrest";

static constexpr const char* kMain = R"goldcrest(import "mid" for Mid
import "lib" for Lib
class T {
  static sum(a, b) { a + b }
  static size(list) { list.count }
  static first(list) { list[0] }
  static greet(name) { "hi " + name }
  static not(b) { !b }
  static same(a) { a == T }
  static idle { null }
  static fails() { Fiber.abort("no") }
  static go() {
    Mid.go()
  }
  static read() { Lib.read([1, "two", 3.9, 0/0, null, 5000000000]) }
  static spin() {
    while (true) {}
  }
}
)goldcrest";

static goldcrest::Options optionsFor(Host& host)
{
  goldcrest::Options options;
  options.host = &host;
  options.write = [&](std::string_view text) { host.printed += text; };
  options.error = [&](const goldcrest::Error& error)
  {
    host.errors.push_back(std::string(error.module) + ":" +
                          std::to_string(error.line) + " " +
                          std::string(error.message));
  };
  return options;
}

static void testBinding()
{
  Host host;
  goldcrest::Options options = optionsFor(host);
  options.bind("main", "T", kMethods);
  goldcrest::Vm vm(std::move(options));
  check(vm.interpret("main", kBindScript), "the bound functions run");
  check(host.printed.empty(), host.printed.c_str());
  for (const std::string& error : host.errors) check(false, error.c_str());

  using namespace std::string_view_literals;
  check(vm.interpret("main", "System.print(\"a\\0b\")") &&
            host.printed == "a\0b\n"sv,
        "a zero byte is printed like any other");

  // What a script handed over outlives its call.
  check(host.kept != nullptr, "a value is kept");
  const goldcrest::Handle count = vm.method("count");
  check(vm.call(host.kept, count) && vm.answer<int>() == 1, "and used later");
  host.kept.reset();

  check(!vm.interpret("main", "class U {\n foreign static count\n}"),
        "a method of a class that nothing is bound to");
  check(!vm.interpret("other", "class T {\n foreign static count\n}"),
        "nor in another module");

  // A foreign class is only a name until something is constructed.
  host.errors.clear();
  check(vm.interpret("main", "foreign class V {\n construct new() {}\n}"),
        "a foreign class that nothing is bound to");
  check(!vm.interpret("main", "V.new()") && !host.errors.empty() &&
            host.errors.front().contains(
                "Could not find the allocator of foreign class 'V'."),
        "has no instances");
}

static void testCalls()
{
  Host host;
  goldcrest::Options options = optionsFor(host);
  options.load = [](std::string_view name) -> std::optional<std::string>
  {
    if (name == "lib") return kLibSource;
    if (name == "mid") return kMidSource;
    return std::nullopt;
  };
  options.interrupt = [](goldcrest::Clock::duration running)
      -> std::optional<std::string>
  {
    if (running < std::chrono::milliseconds(20)) return std::nullopt;
    return "too long";
  };
  options.bind("lib", "Lib", kLib);
  goldcrest::Vm vm(std::move(options));
  host.vm = &vm;

  check(!vm.hasVariable("main", "T"), "no module, no variable");
  if (!vm.interpret("main", kMain))
  {
    for (const std::string& error : host.errors) check(false, error.c_str());
    return;
  }
  check(vm.hasVariable("main", "T") && !vm.hasVariable("main", "U"),
        "a variable is there or not");

  const goldcrest::Handle type = vm.variable("main", "T");
  const goldcrest::Handle sum = vm.method("sum(_,_)");
  check(vm.call(type, sum, 1.5, 2) && vm.answer<double>() == 3.5,
        "numbers in, a number back");
  check(!vm.answer<std::string_view>() && !vm.answer<bool>(),
        "an answer of another type is none");
  check(vm.call(type, vm.method("greet(_)"), "Ada") &&
            vm.answer<std::string_view>() == "hi Ada",
        "a string");
  check(vm.call(type, vm.method("not(_)"), false) && vm.answer<bool>() == true,
        "a bool");
  check(vm.call(type, vm.method("same(_)"), type) && vm.answer<bool>() == true,
        "a handle");
  const std::vector list{1, 2, 3};
  check(vm.call(type, vm.method("size(_)"), list) && vm.answer<int>() == 3,
        "a list, the last argument");
  check(vm.call(type, sum, std::vector{1}, std::vector{2, 3}), "two lists");
  if (const auto joined = vm.answer<goldcrest::List>())
  {
    check(joined->size() == 3 && joined->at<int>(2) == 3, "a list back");
  }
  else check(false, "no list back");
  check(vm.call(type, vm.method("idle")) && !vm.answer<bool>(),
        "null is no bool");
  const auto idle = vm.answer<std::optional<bool>>();
  check(idle.has_value() && !idle->has_value(), "but an optional one");
  check(vm.call(type, vm.method("first(_)"), std::vector<std::optional<int>>{{}}),
        "an optional in");
  check(vm.type(0) == goldcrest::Type::Null, "is null");

  check(host.errors.empty(), "no errors so far");
  check(!vm.call(type, vm.method("fails()")), "a call that throws");
  check(host.errors == std::vector<std::string>{":-1 no", "main:11 fails()"},
        "is reported with its trace");
  check(vm.call(type, sum, 1, 2) && vm.answer<int>() == 3,
        "and the next one works");

  host.errors.clear();
  check(vm.interpret("main", "var =") ==
            std::unexpected(goldcrest::Failure::Compile),
        "a source that does not compile");
  check(host.errors.size() == 1 && host.errors[0].starts_with("main:1 "),
        "is reported with its line");
  check(vm.interpret("main", "import \"none\"") ==
            std::unexpected(goldcrest::Failure::Runtime),
        "a module that is not there");

  check(vm.call(type, vm.method("read()")), "a list is read");
  check(host.numbers == std::vector<std::optional<int>>{1, {}, 3, {}, {}, {}},
        "its whole numbers: not a string, a NaN, null or what an int cannot "
        "hold");
  check(host.strings == std::vector<std::string>{"two"}, "its strings");

  host.errors.clear();
  check(!vm.call(type, vm.method("spin()")), "a script that never returns");
  check(!host.errors.empty() && host.errors[0] == ":-1 too long", "is stopped");

  check(vm.call(type, vm.method("go()")), "the frames are read");
  // Goldcrest has a call with a block on the line the block ends.
  const std::vector<At> stack{{"lib", "twice()", 6},
                              {"mid", "each(_) block argument", 5},
                              {"mid", "go()", 6},
                              {"main", "go()", 13}};
  check(host.stack == stack, "from the line that called, outwards");
  check(std::ranges::empty(vm.frames()), "and there are none after it");
}

// Misspelled names ------------------------------------------------------------

// A fiber can be left by one script and resumed by another.
static void testSuspendedFiber()
{
  Host host;
  goldcrest::Vm vm(optionsFor(host));
  check(vm.interpret("main", R"goldcrest(
var fiber = Fiber.new {
  var before = "before"
  var sent = Fiber.yield("yielded")
  var after = "after"
  System.print("%(before) %(sent) %(after)")
}
fiber.transfer()
)goldcrest"), "a fiber yields to nobody");
  check(vm.interpret("main", "fiber.transfer(\"sent\")") &&
            host.printed == "before sent after\n",
        "and goes on in the next script");
}

static void testNearest()
{
  const std::array<std::string_view, 6> names{"width", "height", "title",
                                              "heights", "x", "left_"};
  const auto nearest = [&](std::string_view name)
  {
    return goldcrest::nearest(name, names);
  };
  check(nearest("widht") == "width", "two letters swapped");
  check(nearest("tittle") == "title", "a letter too many");
  check(nearest("hight") == "height", "one missing");
  check(nearest("Width") == "width", "the wrong case");
  check(nearest("hegiht") == "height", "the nearest of two");
  check(nearest("y").empty(), "nothing is like a short name");
  check(nearest("left").empty(), "a private name");
  check(nearest("colour").empty(), "nothing like it");
  check(nearest("").empty(), "no name");
  check(nearest(std::string(1000, 'w')).empty(), "a long one");
  check(goldcrest::nearest("width", {}).empty(), "nothing to choose from");
}

// What the only error of [source] says after "not defined.".
static std::string hint(const char* source)
{
  std::vector<std::string> errors;
  goldcrest::Vm vm({
      .error = [&](const goldcrest::Error& error)
      {
        errors.emplace_back(error.message);
      },
      .load = [](std::string_view name) -> std::optional<std::string>
      {
        if (name == "shapes")
        {
          return "class Shape {}\nclass Square is Shape {\n"
                 "  static side { 1 }\n}";
        }
        if (name == "app") return "import \"shapes\" for Square\nvar Size = 1";
        return std::nullopt;
      },
  });
  check(vm.interpret("main", "var Window = 1\nimport \"app\""), "the modules");
  check(errors.empty() && !vm.interpret("main", source), "an unknown variable");

  if (errors.size() != 1) return "not one error";
  const std::string before = "not defined.";
  const std::size_t at = errors[0].find(before);
  return at == std::string::npos ? errors[0]
                                 : errors[0].substr(at + before.size());
}

static void testVariableHints()
{
  check(hint("Windwo.abs") == " Did you mean 'Window'?", "a variable");
  check(hint("var Height = 1\nHieght.abs") == " Did you mean 'Height'?",
        "one of the same source");
  check(hint("Hieght.abs\nvar Height = 1") == " Did you mean 'Height'?",
        "one from further down");
  check(hint("var canvas = Canvas.new()").empty(),
        "not a variable for a class");
  check(hint("system.print(1)") == " Did you mean 'System'?",
        "but a class for a variable");
  check(hint("Sytem.print(1)") == " Did you mean 'System'?",
        "a class of the core library");
  check(hint("Fn.new {\n  var step = 1\n  stpe.abs\n}") ==
            " Did you mean 'step'?",
        "a local variable");
  check(hint("Fn.new {|step|\n  Fn.new { stpe.abs }\n}") ==
            " Did you mean 'step'?",
        "one from outside");
  check(hint("Fn.new {\n  if (true) {\n    var step = 1\n  }\n  stpe.abs\n}")
            .empty(),
        "not one that is gone");
  check(hint("Square.side") == " Did you forget to import it from \"shapes\"?",
        "a class of another module, where it is defined");
  check(hint("Size.abs").empty(), "only a class");
  check(hint("Unheard.of").empty(), "nothing to say");
}

// What a VM has allocated.
struct Memory
{
  std::map<void*, size_t> sizes;
  size_t inUse = 0;
  int errors = 0;

  static void* reallocate(void* memory, size_t size, void* host)
  {
    Memory& self = *static_cast<Memory*>(host);
    if (memory != nullptr)
    {
      const auto found = self.sizes.find(memory);
      if (found == self.sizes.end())
      {
        self.errors++;
        return nullptr;
      }
      self.inUse -= found->second;
      self.sizes.erase(found);
    }
    if (size == 0)
    {
      std::free(memory);
      return nullptr;
    }

    memory = std::realloc(memory, size);
    self.sizes[memory] = size;
    self.inUse += size;
    return memory;
  }
};

static int tokensMade = 0;
static int tokensFinalized = 0;

// Objects of all sizes, some in between collected and their memory used again,
// and foreign ones that are collected together with their class.
static const char* kHeapScript = R"(
class Pair {
  construct new(a, b) {
    _a = a
    _b = b
  }
  a { _a }
  b { _b }
}

class Empty {
  construct new() {}
}

class Heap {
  static fill() {
    __kept = []
    __empty = []
    for (i in 0...20000) {
      var name = "x" * (i % 400)
      var pair = Pair.new(i, name)
      if (i % 3 == 0) __kept.add([pair, i..i + 1, {i: name}, Fn.new { pair }])
      var empty = Empty.new()
      if (i % 3 == 0) __empty.add(empty)
      if (i % 5000 == 0) System.gc()
    }
    System.gc()
    for (i in 0...5000) Pair.new(i, i.toString)
  }

  static isIntact {
    var i = 0
    for (kept in __kept) {
      var pair = kept[0]
      var name = "x" * (i % 400)
      if (pair.a != i || pair.b != name || kept[1] != (i..i + 1)) return false
      if (kept[2][i] != name || kept[3].call() != pair) return false
      i = i + 3
    }
    for (empty in __empty) {
      if (!(empty is Empty)) return false
    }
    return __kept.count == 6667 && __empty.count == 6667
  }

  static drop() {
    __kept = null
    __empty = null
    System.gc()
  }

  static tokens() {
    for (i in 0...100) {
      foreign class Token {
        construct new() {}
      }
      Token.new()
      Token.new()
    }
  }
}
)";

static void testHeap()
{
  Memory memory;
  goldcrest::Options options;
  options.host = &memory;
  options.reallocate = Memory::reallocate;
  options.foreignClass = [](std::string_view, std::string_view)
  {
    return goldcrest::ForeignClass{
        .allocate = [](goldcrest::Vm& vm)
        {
          vm.emplace<int>(0, 0, ++tokensMade);
        },
        .finalize = [](void* data)
        {
          if (*static_cast<int*>(data) > 0) tokensFinalized++;
        }};
  };

  std::optional<goldcrest::Vm> vm(std::in_place, options);
  const auto run = [&vm](const char* source)
  {
    return vm->interpret("main", source);
  };

  check(run(kHeapScript), "a script for the heap");
  check(run("Heap.drop()"), "nothing yet");
  const size_t before = memory.inUse;

  check(run("Heap.fill()"), "objects of all sizes");
  check(run("if (!Heap.isIntact) Fiber.abort(\"broken\")"), "are intact");
  const size_t filled = memory.inUse;
  check(run("Heap.drop()"), "and go");
  check(filled > before + 4'000'000, "they took memory");

  // A collection leaves as much as the next one is put off by.
  check(memory.inUse < before + 2 * options.minHeapSize, "and gave it back");

  check(run("Heap.tokens()\nSystem.gc()"), "foreign objects");
  check(tokensMade == 200 && tokensFinalized == 200, "finalized once each");

  check(run("var Last = Heap.fill()"), "a heap to free at the end");
  vm.reset();
  check(memory.inUse == 0 && memory.sizes.empty(), "nothing is left");
  check(memory.errors == 0, "and nothing was freed twice");
}

int main()
{
  testHeap();
  testBinding();
  testCalls();
  testSuspendedFiber();
  testNearest();
  testVariableHints();
  if (failures > 0) return 1;
  printf("goldcrest_hpp: ok\n");
  return 0;
}
