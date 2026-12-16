#ifndef goldcrest_hpp
#define goldcrest_hpp

// Goldcrest for a host in C++: a VM that frees itself, calls into Goldcrest,
// and C++ functions a script can call.
//
//   double add(Counter& counter, double n) { return counter.total += n; }
//
//   constexpr goldcrest::Binding kCounter[] = {goldcrest::method<"add", add>()};
//
//   goldcrest::Options options;
//   options.host = &counter;
//   options.write = [](std::string_view text) { std::cout << text; };
//   options.error = [](const goldcrest::Error& error) { ... };
//   options.bind("main", "Counter", kCounter);
//
//   goldcrest::Vm vm(options);
//   vm.interpret("main", R"(
//     class Counter {
//       foreign static add(n)
//       static reaches(limit) { add(0) >= limit }
//     }
//   )");
//
//   const goldcrest::Handle counter = vm.variable("main", "Counter");
//   const goldcrest::Handle reaches = vm.method("reaches(_)");
//   if (vm.call(counter, reaches, 10)) ... vm.answer<bool>() ...
//
// A foreign method can also be written by hand, as a function that takes the Vm
// and reads and sets its slots. Foreign classes and maps need that.

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <concepts>
#include <cstddef>
#include <cstdlib>
#include <exception>
#include <expected>
#include <functional>
#include <limits>
#include <memory>
#include <new>
#include <optional>
#include <ranges>
#include <span>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vector>

// The Goldcrest semantic version number components.
#define GOLDCREST_VERSION_MAJOR 0
#define GOLDCREST_VERSION_MINOR 1
#define GOLDCREST_VERSION_PATCH 0

// A human-friendly string representation of the version.
#define GOLDCREST_VERSION_STRING "0.1.0"

// A monotonically increasing numeric representation of the version number. Use
// this if you want to do range checks over versions.
#define GOLDCREST_VERSION_NUMBER (GOLDCREST_VERSION_MAJOR * 1000000 +          \
                                GOLDCREST_VERSION_MINOR * 1000 +               \
                                GOLDCREST_VERSION_PATCH)

#ifndef GOLDCREST_API
  #if defined(_MSC_VER) && defined(GOLDCREST_API_DLLEXPORT)
    #define GOLDCREST_API __declspec( dllexport )
  #else
    #define GOLDCREST_API
  #endif
#endif //GOLDCREST_API

// What a Vm and a Handle are on the inside: see goldcrest_vm.h.
struct GoldcrestVM;
struct GoldcrestHandle;

namespace goldcrest
{

class Vm;

// A string with the zero at its end that the compiler wants of a source.
class CString
{
 public:
  CString(const char* text) : text_(text) {}
  CString(const std::string& text) : text_(text.c_str()) {}

  operator const char*() const { return text_; }

 private:
  const char* text_;
};

struct ReleaseHandle
{
  Vm* vm = nullptr;

  GOLDCREST_API void operator()(GoldcrestHandle* handle) const;
};

// A value or a method the VM keeps for the host: it is not collected until this
// goes. It must not outlive its VM: declare it after.
using Handle = std::unique_ptr<GoldcrestHandle, ReleaseHandle>;

// What came of running some code: nothing, or which way it failed. The details
// went to [Options::error] by then.
enum class Failure
{
  // It did not compile, and nothing of it ran.
  Compile,

  // It ended with a runtime error.
  Runtime
};

using Result = std::expected<void, Failure>;

using Clock = std::chrono::steady_clock;

// What a Vm is made with ------------------------------------------------------

enum class ErrorType
{
  // A syntax or resolution error detected at compile time.
  Compile,

  // The error message for a runtime error.
  Runtime,

  // One entry of a runtime error's stack trace.
  StackTrace
};

// What a script did wrong.
//
// An error detected during compile time is reported once, with the resolved name
// of the [module], the [line] where the error occurs, and the compiler's
// [message].
//
// A runtime error is reported once with its [message], without a module and with
// -1 for the line. After that comes one of the type StackTrace for each line in
// the stack trace. Each of those has the resolved [module] and the [line], and
// [message] is the name of the method or function. The middle of a very deep
// stack trace is left out.
struct Error
{
  ErrorType type;
  std::string_view module;
  int line;
  std::string_view message;
};

// A function callable from Goldcrest code. Its slots have the receiver and the
// arguments: see [Vm].
using ForeignMethod = void (*)(Vm& vm);

// Frees what an object of a foreign class owns. It has no access to the VM,
// which is in the middle of a garbage collection.
using Finalizer = void (*)(void* data);

// How the objects of a foreign class are made and go.
struct ForeignClass
{
  // Called when an object is created. It must call [Vm::setNewForeign] or
  // [Vm::emplace] exactly once, or abort the fiber.
  ForeignMethod allocate = nullptr;

  // Called when the garbage collector is about to free an object. Not needed if
  // there is nothing to do.
  Finalizer finalize = nullptr;
};

// A foreign static method: its signature, as Goldcrest spells it, and what runs
// it. See method() and getter().
struct Binding
{
  const char* signature;
  ForeignMethod fn;
};

// The foreign static methods of a class.
struct BoundClass
{
  std::string module;
  std::string name;
  std::span<const Binding> methods;
};

struct Options
{
  // The host's own object, for [Vm::host] and for functions bound with method()
  // that take it as their first parameter. It must be of the very type they name.
  void* host = nullptr;

  // Displays the text of System.print() and the like. It comes in pieces: the
  // end of a line is one of its own.
  std::function<void(std::string_view text)> write;

  std::function<void(const Error& error)> error;

  // The source of the module that a script imports, or nullopt if there is none.
  // It is asked for once: later imports get the same module. "random" and "meta"
  // are Goldcrest's own when this does not know them.
  std::function<std::optional<std::string>(std::string_view name)> load;

  // Asked every so often while a script runs, with how long it has been running
  // for: since interpret() or call(), or the last restartClock(). A message stops
  // the script with it as the runtime error. This must not call into the VM.
  //
  // A script can catch the error with `Fiber.try()`. One that then goes on
  // looping is asked about again.
  std::function<std::optional<std::string>(Clock::duration running)> interrupt;

  // The name of the module that [importer] means by [name], for relative imports
  // say. It is what the module is called from then on: it is passed to [load],
  // tells two imports of one module, and is in the stack traces. nullopt is a
  // runtime error. Without this, modules are called what the import says.
  std::function<std::optional<std::string>(std::string_view importer,
                                           std::string_view name)> resolve;

  // The methods bound with bind().
  std::vector<BoundClass> classes = {};

  // Finds a foreign method that is not in [classes], or returns nullptr, which is
  // a runtime error.
  std::function<ForeignMethod(std::string_view module,
                              std::string_view className, bool isStatic,
                              std::string_view signature)> foreignMethod;

  std::function<ForeignClass(std::string_view module,
                             std::string_view className)> foreignClass;

  // Handles all explicit memory management of the VM, with [host] as the last
  // argument. Without it, that is realloc() and free().
  //
  // - To allocate new memory, [memory] is nullptr and [newSize] is the desired
  //   size. It should return the allocated memory.
  //
  // - To grow or shrink an allocation, [memory] is the memory and [newSize] is the
  //   desired size. It should return [memory] if that is done in place, or a new
  //   pointer if it had to move it.
  //
  // - To free memory, [memory] is the memory to free and [newSize] is zero. It
  //   should return nullptr.
  void* (*reallocate)(void* memory, std::size_t newSize, void* host) = nullptr;

  // The number of bytes Goldcrest will allocate before triggering the first
  // garbage collection.
  std::size_t initialHeapSize = 10 * 1024 * 1024;

  // After a collection occurs, the threshold for the next one is determined from
  // the number of bytes remaining in use. This keeps it from getting too small,
  // which would lead to a large number of collections as the heap grows back to a
  // usable size.
  std::size_t minHeapSize = 1024 * 1024;

  // The amount of additional memory Goldcrest will use after a collection, as a
  // percentage of what is still in use.
  //
  // For example, say that this is 50. After a garbage collection, when there
  // are 400 bytes of memory still in use, the next collection will be triggered
  // after a total of 600 bytes are allocated (including the 400 already in
  // use.)
  //
  // Setting this to a smaller number wastes less memory, but triggers more
  // frequent garbage collections.
  int heapGrowthPercent = 50;

  // Makes [methods] the foreign static methods of a class, for when a script
  // declares it. They must outlive the VM.
  void bind(std::string module, std::string className,
            std::span<const Binding> methods)
  {
    classes.push_back({std::move(module), std::move(className), methods});
  }
};

// The VM ----------------------------------------------------------------------

// The type of an object stored in a slot.
//
// This is not necessarily the object's *class*, but instead its low level
// representation type.
enum class Type
{
  Bool,
  Num,
  Foreign,
  List,
  Map,
  Null,
  String,

  // The object is of a type that isn't accessible to the host.
  Unknown
};

// A call that is running: see [Vm::frames].
struct Frame
{
  std::string_view module;

  // The method or function, as a stack trace names it.
  std::string_view function;

  // The line it is on: for all but the innermost, where it called the next one.
  int line;
};

class List;

// A single virtual machine for executing Goldcrest code. Goldcrest has no
// global state, so all state stored by a running interpreter lives here.
class GOLDCREST_API Vm
{
 public:
  explicit Vm(Options options = {});

  // A foreign method is given the VM it runs in, so that stays where it is.
  Vm(const Vm&) = delete;
  Vm& operator=(const Vm&) = delete;

  // Runs [source] as (more of) a module.
  Result interpret(std::string_view module, CString source);

  bool hasModule(std::string_view module) const;
  bool hasVariable(std::string_view module, std::string_view name) const;

  // A top-level variable of a module, which must be there. A class is one.
  Handle variable(std::string_view module, std::string_view name);

  // A method for call(), as Goldcrest spells it: "tick(_)", or "idle" for a
  // getter.
  Handle method(std::string_view signature);

  // Calls [method] on [receiver], with an argument for each of its parameters. Not
  // for a foreign method that Goldcrest called.
  template <typename... Args>
  Result call(const Handle& receiver, const Handle& method, const Args&... args)
  {
    ensureSlots(1 + static_cast<int>(sizeof...(Args)));
    set(0, receiver);
    [[maybe_unused]] int slot = 1;
    (set(slot++, args), ...);
    return call(method);
  }

  // Calls [method] with the receiver that was set in slot 0 and the arguments in
  // the slots after it. What it returns is in slot 0 then.
  Result call(const Handle& method);

  // What the last call() returned, if it is a [T]. Only after one that worked; a
  // string is good until the next.
  template <typename T>
  std::optional<T> answer()
  {
    if (!holds<T>(0)) return std::nullopt;
    return get<T>(0);
  }

  // The host that [Options] had.
  template <typename Host>
  Host& host() const { return *static_cast<Host*>(hostObject()); }

  // Immediately runs the garbage collector to free unused memory.
  void collectGarbage();

  // Slots ---------------------------------------------------------------------
  //
  // The interface Goldcrest provides to a foreign method is like a register
  // machine: you are given a numbered array of slots that values can be read
  // from and written to. Values always live in a slot, unless they are captured
  // in a Handle, for the garbage collector to find them.
  //
  // When your foreign function is called, the receiver is in slot 0 and the
  // arguments are in the slots after that. You are free to read and write to
  // those slots as you want. If you want more to use as scratch space, call
  // ensureSlots().
  //
  // When your function returns, every slot except slot zero is discarded and the
  // value in slot zero is used as the return value of the method. If you don't
  // store a return value in that slot yourself, it will retain its previous
  // value, the receiver.
  //
  // The functions for lists and maps work with values already in a slot. So, to
  // add an element to a list, you put the list in one slot and the element in
  // another, and insertInList() takes it from there.
  //
  // The goal of this is to be easy to use while not compromising performance.
  // The latter means it does not do type or bounds checking at runtime except
  // using assertions which are generally removed from release builds: ask type()
  // or holds() first if the script may have passed anything.

  // The number of slots there are.
  int slotCount() const;

  // Ensures that there are at least [count] slots.
  void ensureSlots(int count);

  Type type(int slot) const;

  // Whether [slot] holds a [T]:
  //
  // - A number. NaN is none, as it is what a script gets by mistake and what C++
  //   rarely expects; nor is a number that an integer type has no room for.
  // - A bool, a string as std::string_view, or a List.
  // - A Handle: whatever is there.
  // - An optional of those, where null is nullopt.
  template <typename T>
  bool holds(int slot) const;

  // The [T] in [slot], which holds one. An integer drops the fraction. A string is
  // good for as long as Goldcrest keeps it: an argument, until the method
  // returns.
  template <typename T>
  T get(int slot);

  // Sets [slot] to a number, a bool, a string, nullptr as null, what a Handle
  // keeps, an optional of those, or any range of them as a list. The elements of a
  // list pass through the slots after [slot].
  template <typename T>
  void set(int slot, const T& value);

  // Sets [slot] to a new empty list or map.
  void setNewList(int slot);
  void setNewMap(int slot);

  // The number of elements in the list in [slot].
  int listCount(int slot) const;

  // Copies element [index] of the list in [listSlot] to or from [elementSlot].
  // Negative indexes count from the end.
  void getListElement(int listSlot, int index, int elementSlot);
  void setListElement(int listSlot, int index, int elementSlot);

  // Inserts the value in [elementSlot] into the list in [listSlot] at [index]. As
  // in Goldcrest, negative indexes can be used to insert from the end: -1
  // appends.
  void insertInList(int listSlot, int index, int elementSlot);

  // The number of entries in the map in [slot].
  int mapCount(int slot) const;

  // Whether the key in [keySlot] is in the map in [mapSlot].
  bool mapContainsKey(int mapSlot, int keySlot);

  // Copies the value of the key in [keySlot] to or from [valueSlot]. A key that
  // the map does not have gives null.
  void getMapValue(int mapSlot, int keySlot, int valueSlot);
  void setMapValue(int mapSlot, int keySlot, int valueSlot);

  // Removes the key in [keySlot] from the map, and sets [removedSlot] to the value
  // it had, or null.
  void removeMapValue(int mapSlot, int keySlot, int removedSlot);

  // Sets [slot] to a top-level variable of a module, which must be there.
  void getVariable(std::string_view module, std::string_view name, int slot);

  // Sets [slot] to a new object of the foreign class in [classSlot], with [size]
  // bytes of data, which are zero. Returns those.
  //
  // This does not invoke the class's constructor on the new object. If you need
  // that to happen, call the constructor from Goldcrest, which will then call the
  // allocator of the class. In there, call this to create the object and then the
  // constructor will be invoked when the allocator returns.
  void* setNewForeign(int slot, int classSlot, std::size_t size);

  // The same with a [T], made from [args], for the data. Destroying it, if it
  // needs that, is up to the finalizer of the class.
  template <typename T, typename... Args>
  T& emplace(int slot, int classSlot, Args&&... args)
  {
    static_assert(alignof(T) <= alignof(void*), "The data is not aligned so.");
    return *new (setNewForeign(slot, classSlot, sizeof(T)))
        T(std::forward<Args>(args)...);
  }

  // The data of the foreign object in [slot].
  void* foreignData(int slot) const;

  template <typename T>
  T& foreign(int slot) const { return *static_cast<T*>(foreignData(slot)); }

  // Ends the running foreign method with a runtime error: the value in [slot], or
  // a string.
  void abortFiber(int slot);
  void abortFiber(std::string_view message)
  {
    set(0, message);
    abortFiber(0);
  }

  // Where the script is ---------------------------------------------------------

  // The calls running in the current fiber, the innermost first, as Frames: for a
  // foreign method to find out who called it. Those that a script's author has no
  // source of, in the core library, are left out. The view is good until the
  // method returns.
  auto frames() const
  {
    return std::views::iota(0, frameCount()) |
           std::views::transform([this](int index) { return frame(index); }) |
           std::views::filter([](const auto& frame) { return frame.has_value(); }) |
           std::views::transform([](const auto& frame) { return *frame; });
  }

  // For [Options::interrupt]: how long the script has been running. One that got
  // somewhere starts anew, and time the host spent does not count.
  Clock::duration running() const { return Clock::now() - began_; }
  void restartClock() { began_ = Clock::now(); }
  void leaveOut(Clock::duration time) { began_ += time; }

  // For the VM's own code.
  GoldcrestVM* internals() const { return vm_.get(); }

 private:
  friend struct ReleaseHandle;

  struct Free
  {
    void operator()(GoldcrestVM* vm) const;
  };

  void* hostObject() const;

  int frameCount() const;
  std::optional<Frame> frame(int index) const;

  // What get() and set() are made of.
  bool getBool(int slot) const;
  double getNum(int slot) const;
  std::string_view getString(int slot) const;
  Handle getHandle(int slot);
  void setNull(int slot);
  void setBool(int slot, bool value);
  void setNum(int slot, double value);
  void setString(int slot, std::string_view value);
  void setHandle(int slot, const Handle& value);

  Clock::time_point began_ = Clock::now();
  std::unique_ptr<GoldcrestVM, Free> vm_;
};

// The list in a slot, read an element at a time through a slot after the ones in
// use. Good for as long as the slot is.
class List
{
 public:
  List(Vm& vm, int slot) : vm_(&vm), slot_(slot), element_(vm.slotCount()) {}

  int size() const { return vm_->listCount(slot_); }

  // Element [index], which must be there, if it is a [T].
  template <typename T>
  std::optional<T> at(int index) const
  {
    vm_->ensureSlots(element_ + 1);
    vm_->getListElement(slot_, index, element_);
    if (!vm_->holds<T>(element_)) return std::nullopt;
    return vm_->get<T>(element_);
  }

 private:
  Vm* vm_;
  int slot_;
  int element_;
};

// The one of [names] that [name] is most likely a misspelling of, for a message
// about a name that is not known; empty if none is like it. The VM's own errors
// find their suggestions the same way.
GOLDCREST_API std::string_view nearest(std::string_view name,
                                     std::span<const std::string_view> names);

namespace detail
{

template <typename T>
inline constexpr bool kIsOptional = false;
template <typename T>
inline constexpr bool kIsOptional<std::optional<T>> = true;

}  // namespace detail

template <typename T>
bool Vm::holds(int slot) const
{
  if constexpr (detail::kIsOptional<T>)
  {
    return type(slot) == Type::Null || holds<typename T::value_type>(slot);
  }
  else if constexpr (std::same_as<T, bool>)
  {
    return type(slot) == Type::Bool;
  }
  else if constexpr (std::is_arithmetic_v<T>)
  {
    if (type(slot) != Type::Num) return false;
    const double value = getNum(slot);
    if constexpr (std::floating_point<T>)
    {
      return !std::isnan(value);
    }
    else
    {
      static_assert(sizeof(T) <= 4, "A double does not have every value of a "
                                    "wider integer: take a double.");
      using Limits = std::numeric_limits<T>;
      return value > static_cast<double>(Limits::min()) - 1.0 &&
             value < static_cast<double>(Limits::max()) + 1.0;
    }
  }
  else if constexpr (std::same_as<T, std::string_view>)
  {
    return type(slot) == Type::String;
  }
  else if constexpr (std::same_as<T, List>)
  {
    return type(slot) == Type::List;
  }
  else if constexpr (std::same_as<T, Handle>)
  {
    return true;
  }
  else
  {
    static_assert(false, "A slot is not read as this type.");
  }
}

template <typename T>
T Vm::get(int slot)
{
  if constexpr (detail::kIsOptional<T>)
  {
    if (type(slot) == Type::Null) return std::nullopt;
    return get<typename T::value_type>(slot);
  }
  else if constexpr (std::same_as<T, bool>) return getBool(slot);
  else if constexpr (std::same_as<T, std::string_view>) return getString(slot);
  else if constexpr (std::same_as<T, List>) return List(*this, slot);
  else if constexpr (std::same_as<T, Handle>) return getHandle(slot);
  else if constexpr (std::is_arithmetic_v<T>)
  {
    return static_cast<T>(getNum(slot));
  }
  else static_assert(false, "A slot is not read as this type.");
}

template <typename T>
void Vm::set(int slot, const T& value)
{
  if constexpr (std::same_as<T, Handle>) setHandle(slot, value);
  else if constexpr (std::same_as<T, std::nullptr_t>) setNull(slot);
  else if constexpr (detail::kIsOptional<T>)
  {
    if (value) set(slot, *value);
    else setNull(slot);
  }
  else if constexpr (std::same_as<T, bool>) setBool(slot, value);
  else if constexpr (std::is_arithmetic_v<T>)
  {
    setNum(slot, static_cast<double>(value));
  }
  else if constexpr (std::convertible_to<const T&, std::string_view>)
  {
    setString(slot, value);
  }
  else if constexpr (std::ranges::input_range<const T&>)
  {
    ensureSlots(slot + 2);
    setNewList(slot);
    for (const auto& element : value)
    {
      set(slot + 1, element);
      insertInList(slot, -1, slot + 1);
    }
  }
  else
  {
    static_assert(false, "A slot is not set from this type.");
  }
}

// Functions a script can call -------------------------------------------------

namespace detail
{

template <typename T>
inline constexpr bool kIsExpected = false;
template <typename T, typename E>
inline constexpr bool kIsExpected<std::expected<T, E>> = true;

template <typename T>
constexpr const char* nameOf()
{
  if constexpr (kIsOptional<T>) return nameOf<typename T::value_type>();
  else if constexpr (std::same_as<T, bool>) return "a bool";
  else if constexpr (std::same_as<T, std::string_view>) return "a string";
  else if constexpr (std::same_as<T, List>) return "a list";
  else return "a number";
}

// Sets slot 0 to what [run] returns.
template <typename Run>
void answer(Vm& vm, Run run)
{
  using T = std::invoke_result_t<Run>;
  if constexpr (std::is_void_v<T>)
  {
    run();
    vm.set(0, nullptr);
  }
  else if constexpr (kIsExpected<T>)
  {
    const T result = run();
    if (!result) return vm.abortFiber(result.error());
    answer(vm, [&]() -> decltype(auto) { return *result; });
  }
  else
  {
    vm.set(0, run());
  }
}

// A method's name as a template argument.
template <std::size_t N>
struct Name
{
  char text[N];

  consteval Name(const char (&name)[N]) { std::ranges::copy(name, text); }
};

// "name(_,_)", or the name alone for a getter.
template <Name kName, std::size_t kArity, bool kGetter>
inline constexpr auto kSignature = []
{
  constexpr std::size_t length = sizeof(kName.text) - 1;
  std::array<char, length + (kGetter ? 0 : 2 + 2 * kArity) + 1> out{};
  char* at = std::ranges::copy_n(kName.text, length, out.data()).out;
  if (!kGetter)
  {
    *at++ = '(';
    for (std::size_t i = 0; i < kArity; i++)
    {
      if (i > 0) *at++ = ',';
      *at++ = '_';
    }
    *at++ = ')';
  }
  return out;
}();

// Whether argument [index] is a [T]. If not, that is the error.
template <typename T>
bool check(Vm& vm, const char* name, int index)
{
  if (vm.holds<T>(index)) return true;
  vm.abortFiber(std::string(name) + ": argument " + std::to_string(index) +
                " must be " + nameOf<T>());
  return false;
}

// The foreign method that runs [kFn]. [Host] is void if that takes none.
template <Name kName, auto kFn, typename Host, typename... Args>
void call(Vm& vm)
{
  [&]<std::size_t... I>(std::index_sequence<I...>)
  {
    if (!(check<Args>(vm, kName.text, static_cast<int>(I + 1)) && ...)) return;

    // The interpreter is not made for an exception to pass through it.
    try
    {
      answer(vm, [&]() -> decltype(auto)
      {
        if constexpr (std::is_void_v<Host>)
        {
          return kFn(vm.get<Args>(static_cast<int>(I + 1))...);
        }
        else
        {
          return kFn(vm.host<Host>(),
                     vm.get<Args>(static_cast<int>(I + 1))...);
        }
      });
    }
    catch (const std::exception& error)
    {
      vm.abortFiber(std::string(kName.text) + ": " + error.what());
    }
  }(std::index_sequence_for<Args...>{});
}

template <Name kName, auto kFn, bool kGetter, typename Host, typename... Args>
constexpr Binding bind()
{
  static_assert(!kGetter || sizeof...(Args) == 0, "A getter has no arguments.");
  return {kSignature<kName, sizeof...(Args), kGetter>.data(),
          call<kName, kFn, Host, Args...>};
}

template <Name kName, auto kFn, bool kGetter,
          typename R, typename Host, typename... Args>
constexpr Binding bind(R (*)(Host&, Args...))
{
  return bind<kName, kFn, kGetter, Host, Args...>();
}

template <Name kName, auto kFn, bool kGetter, typename R, typename... Args>
  requires(!std::is_reference_v<Args> && ...)
constexpr Binding bind(R (*)(Args...))
{
  return bind<kName, kFn, kGetter, void, Args...>();
}

}  // namespace detail

// Binds the function [kFn] as `foreign static name(_,_)`: what the method takes,
// its checks and its answer come from the function's type.
//
// The first parameter may be a reference to the host. The others are the method's
// arguments, of the types [Vm::holds] knows. With an argument of another type the
// function is not called and the fiber is aborted.
//
// What it returns goes back to Goldcrest as [Vm::set] has it, void as null. If
// it returns a std::expected with an error, or throws, that aborts the fiber.
template <detail::Name kName, auto kFn>
constexpr Binding method()
{
  return detail::bind<kName, kFn, false>(kFn);
}

// The same for `foreign static name`.
template <detail::Name kName, auto kFn>
constexpr Binding getter()
{
  return detail::bind<kName, kFn, true>(kFn);
}

}  // namespace goldcrest

#endif
