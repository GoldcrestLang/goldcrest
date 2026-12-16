#ifndef goldcrest_value_h
#define goldcrest_value_h

#include <bit>
#include <concepts>
#include <cstring>
#include <initializer_list>
#include <string_view>
#include <utility>

#include "goldcrest_common.h"
#include "goldcrest_utils.h"

// This defines the built-in types and their core representations in memory.
// Since Goldcrest is dynamically typed, any variable can hold a value of any
// type, and the type can change at runtime. Implementing this efficiently is
// critical for performance.
//
// The main type exposed by this is [Value]. A variable of that type is a storage
// location that can hold any Goldcrest value. The stack, module variables, and
// instance fields are all implemented as variables of type Value.
//
// The built-in types for booleans, numbers, and null are unboxed: their value
// is stored directly in the Value, and copying a Value copies the value. Other
// types--classes, instances of classes, functions, lists, and strings--are all
// reference types. They are stored on the heap and the Value just stores a
// pointer to it. Copying the Value copies a reference to the same object. The
// Goldcrest implementation calls these "Obj", or objects, though to a user, all
// values are objects.
//
// There is also a special singleton value "undefined". It is used internally
// but never appears as a real value to a user. It has two uses:
//
// - It is used to identify module variables that have been implicitly declared
//   by use in a forward reference but not yet explicitly declared. These only
//   exist during compilation and do not appear at runtime.
//
// - It is used to represent unused map entries in an ObjMap.
//
// There are two supported Value representations. The main one uses a technique
// called "NaN tagging" (explained in detail below) to store a number, any of
// the value types, or a pointer, all inside one double-precision floating
// point number. A larger, slower, Value type that uses a struct to store these
// is also supported, and is useful for debugging the VM.
//
// The representation is controlled by the `GOLDCREST_NAN_TAGGING` define. If
// that's defined, Nan tagging is used.

// Identifies which specific type a heap-allocated object is.
enum class ObjType : uint8_t
{
  // No object: free memory, see goldcrest_heap.h.
  None,

  Class,
  Closure,
  Fiber,
  Fn,
  Foreign,
  Instance,
  List,
  Map,
  Module,
  Range,
  String,
  Upvalue
};

struct ObjClass;
struct ObjFiber;

// Base struct for all heap-allocated objects. Each of them has the [ObjType] it
// is known by as its TYPE.
struct Obj
{
  ObjType type;
  bool isDark = false;

  // The object's class.
  ObjClass* classObj = nullptr;

  explicit Obj(ObjType type) : type(type) {}

  // Whether this and [other] are immutable objects of one type with the same data.
  bool hasSameData(const Obj* other) const;

  Obj(const Obj&) = delete;
  Obj& operator=(const Obj&) = delete;

  // Releases all memory this owns, but not that of the object itself: see Heap.
  void destroy();
};

// An IEEE 754 double-precision float is a 64-bit value with bits laid out like:
//
// 1 Sign bit
// | 11 Exponent bits
// | |          52 Mantissa (i.e. fraction) bits
// | |          |
// S[Exponent-][Mantissa------------------------------------------]
//
// The details of how these are used to represent numbers aren't really
// relevant here as long we don't interfere with them. The important bit is NaN.
//
// An IEEE double can represent a few magical values like NaN ("not a number"),
// Infinity, and -Infinity. A NaN is any value where all exponent bits are set:
//
//  v--NaN bits
// -11111111111----------------------------------------------------
//
// Here, "-" means "doesn't matter". Any bit sequence that matches the above is
// a NaN. With all of those "-", it obvious there are a *lot* of different
// bit patterns that all mean the same thing. NaN tagging takes advantage of
// this. We'll use those available bit patterns to represent things other than
// numbers without giving up any valid numeric values.
//
// NaN values come in two flavors: "signalling" and "quiet". The former are
// intended to halt execution, while the latter just flow through arithmetic
// operations silently. We want the latter. Quiet NaNs are indicated by setting
// the highest mantissa bit:
//
//             v--Highest mantissa bit
// -[NaN      ]1---------------------------------------------------
//
// If all of the NaN bits are set, it's not a number. Otherwise, it is.
// That leaves all of the remaining bits as available for us to play with. We
// stuff a few different kinds of things here: special singleton values like
// "true", "false", and "null", and pointers to objects allocated on the heap.
// We'll use the sign bit to distinguish singleton values from pointers. If
// it's set, it's a pointer.
//
// v--Pointer or singleton?
// S[NaN      ]1---------------------------------------------------
//
// For singleton values, we just enumerate the different values. We'll use the
// low bits of the mantissa for that, and only need a few:
//
//                                                 3 Type bits--v
// 0[NaN      ]1------------------------------------------------[T]
//
// For pointers, we are left with 51 bits of mantissa to store an address.
// That's more than enough room for a 32-bit address. Even 64-bit machines
// only actually use 48 bits for addresses, so we've got plenty. We just stuff
// the address right into the mantissa.
//
// Ta-da, double precision numbers, pointers, and a bunch of singleton values,
// all stuffed into a single 64-bit sequence. Even better, we don't have to
// do any masking or work to extract number values: they are unmodified. This
// means math on numbers is fast.
class Value
{
public:
  // What a value is when it is neither a number nor an object.
  enum class Tag
  {
    // With NaN tagging, the NaN that looks like a singleton. It is a number.
    NaN,
    Null,
    False,
    True,
    Undefined
  };

  // Not initialized.
  Value() = default;

  // These are templates so that nothing is converted on the way here: a pointer
  // is no bool, and neither is an int.
  explicit Value(std::same_as<bool> auto boolean)
    : Value(boolean ? Tag::True : Tag::False) {}

  template <typename Number>
    requires (std::integral<Number> || std::floating_point<Number>)
          && (!std::same_as<Number, bool>) && (!std::same_as<Number, char>)
  explicit Value(Number number) { setNum(static_cast<double>(number)); }

  explicit Value(std::derived_from<Obj> auto* object) { setObj(object); }

  explicit constexpr Value(Tag tag);

  bool isNum() const;
  bool isObj() const;
  bool isNull() const { return isTag(Tag::Null); }
  bool isFalse() const { return isTag(Tag::False); }
  bool isTrue() const { return isTag(Tag::True); }
  bool isUndefined() const { return isTag(Tag::Undefined); }
  bool isBool() const { return isTrue() || isFalse(); }

  // Whether a condition with this value does not hold.
  bool isFalsy() const { return isFalse() || isNull(); }

  // Whether this is an object of the type [T], like ObjList.
  template <std::derived_from<Obj> T>
  bool is() const { return isObj() && asObj()->type == T::TYPE; }

  // The content of the value. These do *not* perform any validation, so must
  // only be used after the value has been ensured to be the right type.
  bool asBool() const { return isTrue(); }
  double asNum() const;
  Obj* asObj() const;

  template <std::derived_from<Obj> T>
  T* as() const { return static_cast<T*>(asObj()); }

  // Which singleton this is.
  Tag tag() const;

  // Whether this and [other] are strictly the same value. This is identity for
  // object values, and having the same bits for unboxed values: not a number is the
  // same as itself, and zero is not the same as negative zero.
  bool isSame(Value other) const;

  // Whether this and [other] are equivalent. Immutable values (null, bools,
  // numbers, ranges, and strings) are equal if they have the same data. All
  // other values are equal if they are identical objects.
  bool equals(Value other) const
  {
    return isSame(other) ||
           (isObj() && other.isObj() && asObj()->hasSameData(other.asObj()));
  }

  // A hash of an unboxed value: all its bits.
  uint64_t bits() const;

private:
  bool isTag(Tag tag) const;
  void setNum(double number);
  void setObj(Obj* object);

#if GOLDCREST_NAN_TAGGING
  // A mask that selects the sign bit.
  static constexpr uint64_t SIGN_BIT = uint64_t{1} << 63;

  // The bits that must be set to indicate a quiet NaN.
  static constexpr uint64_t QNAN = 0x7ffc000000000000;

  // Masks out the tag bits used to identify the singleton value.
  static constexpr uint64_t TAG_MASK = 7;

  uint64_t bits_;
#else
  enum class Type { Num, Obj, Singleton };

  Type type_;
  union
  {
    double num_;
    Obj* obj_;
    Tag tag_;
  };
#endif
};

#if GOLDCREST_NAN_TAGGING

constexpr Value::Value(Tag tag) : bits_(QNAN | static_cast<uint64_t>(tag)) {}

// If the NaN bits are set, it's not a number.
inline bool Value::isNum() const { return (bits_ & QNAN) != QNAN; }

// An object pointer is a NaN with a set sign bit.
inline bool Value::isObj() const
{
  return (bits_ & (QNAN | SIGN_BIT)) == (QNAN | SIGN_BIT);
}

inline bool Value::isTag(Tag tag) const { return bits_ == Value(tag).bits_; }

inline double Value::asNum() const { return std::bit_cast<double>(bits_); }

inline Obj* Value::asObj() const
{
  return reinterpret_cast<Obj*>(
      static_cast<uintptr_t>(bits_ & ~(SIGN_BIT | QNAN)));
}

inline Value::Tag Value::tag() const
{
  return static_cast<Tag>(bits_ & TAG_MASK);
}

// Value types have unique bit representations and we compare object types by
// identity (i.e. pointer), so all we need to do is compare the bits.
inline bool Value::isSame(Value other) const { return bits_ == other.bits_; }

inline uint64_t Value::bits() const { return bits_; }

inline void Value::setNum(double number)
{
  bits_ = std::bit_cast<uint64_t>(number);
}

inline void Value::setObj(Obj* object)
{
  bits_ = SIGN_BIT | QNAN | reinterpret_cast<uintptr_t>(object);
}

#else

constexpr Value::Value(Tag tag) : type_(Type::Singleton), tag_(tag) {}

inline bool Value::isNum() const { return type_ == Type::Num; }
inline bool Value::isObj() const { return type_ == Type::Obj; }

inline bool Value::isTag(Tag tag) const
{
  return type_ == Type::Singleton && tag_ == tag;
}

inline double Value::asNum() const { return num_; }
inline Obj* Value::asObj() const { return obj_; }
inline Value::Tag Value::tag() const { return tag_; }

inline bool Value::isSame(Value other) const
{
  if (type_ != other.type_) return false;
  if (type_ == Type::Num) return bits() == other.bits();
  if (type_ == Type::Obj) return obj_ == other.obj_;
  return tag_ == other.tag_;
}

inline uint64_t Value::bits() const
{
  return isNum() ? std::bit_cast<uint64_t>(num_) : static_cast<uint64_t>(tag_);
}

inline void Value::setNum(double number)
{
  type_ = Type::Num;
  num_ = number;
}

inline void Value::setObj(Obj* object)
{
  type_ = Type::Obj;
  obj_ = object;
}

#endif

static_assert(std::is_trivially_copyable_v<Value>);

inline constexpr Value NULL_VAL{Value::Tag::Null};
inline constexpr Value FALSE_VAL{Value::Tag::False};
inline constexpr Value TRUE_VAL{Value::Tag::True};
inline constexpr Value UNDEFINED_VAL{Value::Tag::Undefined};

using ValueBuffer = Buffer<Value>;

struct FormatArg;
struct ObjList;

// A heap-allocated string object.
struct ObjString : Obj
{
  static constexpr ObjType TYPE = ObjType::String;

  // Number of bytes in the string, not including the null terminator.
  uint32_t length;

  // The hash value of the string's contents.
  uint32_t hash;

  // Inline array of the string's bytes followed by a null terminator.
  char value[FLEXIBLE_ARRAY];

  explicit ObjString(uint32_t length) : Obj(TYPE), length(length) {}

  // Creates a new string and copies [text] into it.
  static ObjString* create(GoldcrestVM* vm, std::string_view text);

  // Creates a new string from all the [parts], one after another.
  static ObjString* concatenate(GoldcrestVM* vm,
                                std::initializer_list<std::string_view> parts);

  // Creates a new string from the [strings], with [separator] between them.
  static ObjString* join(GoldcrestVM* vm, const ObjList* strings,
                         std::string_view separator);

  // Creates a new string from [format] with each "{}" in it replaced by the next
  // of [args]. The values among them have to be strings.
  //
  // This is a very restricted flavor of formatting, intended only for internal
  // use by the VM.
  static ObjString* format(GoldcrestVM* vm, std::string_view format,
                           std::initializer_list<FormatArg> args);

  template <typename... Args>
  static ObjString* format(GoldcrestVM* vm, std::string_view format,
                           Args... args);

  // Creates a new string by taking a range of characters from [source]. The
  // range starts at [start], contains [count] bytes, and increments by [step].
  static ObjString* fromRange(GoldcrestVM* vm, ObjString* source, int start,
                              uint32_t count, int step);

  // Creates the string representation of [number].
  static ObjString* fromNumber(GoldcrestVM* vm, double number);

  // Creates a new string containing the UTF-8 encoding of [codePoint].
  static ObjString* fromCodePoint(GoldcrestVM* vm, int codePoint);

  // Creates a new string of one [byte].
  static ObjString* fromByte(GoldcrestVM* vm, uint8_t byte);

  // The hash code of a string with this [text].
  static uint32_t hashOf(std::string_view text);

  std::string_view text() const { return {value, length}; }
  uint8_t* bytes() { return reinterpret_cast<uint8_t*>(value); }

  // The character that starts at byte [index]: a UTF-8 sequence, or one byte where
  // there is no valid one. Empty in the middle of a sequence.
  std::string_view characterAt(uint32_t index) const;

  // Creates a new string containing the code point that starts at byte [index].
  // If [index] points into the middle of a UTF-8 sequence, that is the one byte.
  ObjString* codePointAt(GoldcrestVM* vm, uint32_t index);

  // Searches for the first occurence of [needle] from [start] on and returns its
  // zero-based offset. Returns `UINT32_MAX` if there is none.
  uint32_t find(const ObjString* needle, uint32_t start) const;
};

// What a "{}" of ObjString::format() may stand for.
struct FormatArg
{
  std::string_view text;

  FormatArg(const char* text) : text(text) {}
  FormatArg(std::string_view text) : text(text) {}
  FormatArg(const ObjString* string) : text(string->text()) {}
  FormatArg(Value string) : text(string.as<ObjString>()->text()) {}
};

template <typename... Args>
ObjString* ObjString::format(GoldcrestVM* vm, std::string_view format,
                             Args... args)
{
  return ObjString::format(vm, format, {FormatArg(args)...});
}

// The dynamically allocated data structure for a variable that has been used
// by a closure. Whenever a function accesses a variable declared in an
// enclosing function, it will get to it through this.
//
// An upvalue can be either "closed" or "open". An open upvalue points directly
// to a [Value] that is still stored on the fiber's stack because the local
// variable is still in scope in the function where it's declared.
//
// When that local variable goes out of scope, the upvalue pointing to it will
// be closed. When that happens, the value gets copied off the stack into the
// upvalue itself. That way, it can have a longer lifetime than the stack
// variable.
//
// Upvalues are garbage collected, but they are not first class Goldcrest
// objects.
struct ObjUpvalue : Obj
{
  static constexpr ObjType TYPE = ObjType::Upvalue;

  // Pointer to the variable this upvalue is referencing.
  Value* value;

  // The fiber whose stack [value] points into while the upvalue is open, nullptr
  // once it is closed. It keeps that stack alive: a fiber that is never resumed
  // doesn't close its upvalues.
  ObjFiber* fiber;

  // If the upvalue is closed (i.e. the local variable it was pointing to has
  // been popped off the stack) then the closed-over value will be hoisted out
  // of the stack into here. [value] will then be changed to point to this.
  Value closed = NULL_VAL;

  // Open upvalues are stored in a linked list by the fiber. This points to the
  // next upvalue in that list.
  ObjUpvalue* nextOpen = nullptr;

  ObjUpvalue(ObjFiber* fiber, Value* value)
    : Obj(TYPE), value(value), fiber(fiber) {}

  // Creates a new open upvalue pointing to [value] on the stack of [fiber].
  static ObjUpvalue* create(GoldcrestVM* vm, ObjFiber* fiber, Value* value);
};

// The type of a primitive function.
//
// Primitives are similar to foreign functions, but have more direct access to
// VM internals. It is passed the arguments in [args]. If it returns a value,
// it places it in `args[0]` and returns `true`. If it causes a runtime error
// or modifies the running fiber, it returns `false`.
using Primitive = bool (*)(GoldcrestVM* vm, Value* args);

// TODO: See if it's actually a perf improvement to have this in a separate
// struct instead of in ObjFn.
// Stores debugging information for a function used for things like stack
// traces.
struct FnDebug
{
  // The name of the function.
  VmArray<char> name;

  // An array of line numbers. There is one element in this array for each
  // bytecode in the function's bytecode array. The value of that element is
  // the line in the source code that generated that instruction.
  IntBuffer sourceLines;

  explicit FnDebug(GoldcrestVM* vm) : name(nullptr, {vm}), sourceLines(vm) {}
};

// A loaded module and the top-level variables it defines.
//
// While this is an Obj and is managed by the GC, it never appears as a
// first-class object in Goldcrest.
struct ObjModule : Obj
{
  static constexpr ObjType TYPE = ObjType::Module;

  // The currently defined top-level variables.
  ValueBuffer variables;

  // Symbol table for the names of all module variables. Indexes here directly
  // correspond to entries in [variables].
  SymbolTable variableNames;

  // The name of the module.
  ObjString* name;

  ObjModule(GoldcrestVM* vm, ObjString* name)
    : Obj(TYPE), variables(vm), variableNames(vm), name(name) {}

  static ObjModule* create(GoldcrestVM* vm, ObjString* name);

  // The value of the variable called [name], which has to exist.
  Value variable(std::string_view name) const
  {
    return variables[variableNames.find(name)];
  }

  // Adds a new implicitly declared top-level variable named [name] based on a
  // use site occurring on [line].
  //
  // Does not check to see if a variable with that name is already declared or
  // defined. Returns the symbol for the new variable or -2 if there are too many
  // variables defined.
  int declare(std::string_view name, int line);

  // Adds a new top-level variable named [name], and optionally populates [line]
  // with the line of the implicit first use (it can be nullptr).
  //
  // Returns the symbol for the new variable, -1 if a variable with the given
  // name is already defined, or -2 if there are too many variables defined.
  // Returns -3 if this is a top-level lowercase variable (localname) that was
  // used before being defined.
  int define(std::string_view name, Value value, int* line = nullptr);
};

// A function object. It wraps and owns the bytecode and other debug information
// for a callable chunk of code.
//
// Function objects are not passed around and invoked directly. Instead, they
// are always referenced by an [ObjClosure] which is the real first-class
// representation of a function. This isn't strictly necessary if they function
// has no upvalues, but lets the rest of the VM assume all called objects will
// be closures.
struct ObjFn : Obj
{
  static constexpr ObjType TYPE = ObjType::Fn;

  ByteBuffer code;
  ValueBuffer constants;

  // The module where this function was defined.
  ObjModule* module;

  // The maximum number of stack slots this function may use.
  int maxSlots;

  // The number of upvalues this function closes over.
  int numUpvalues = 0;

  // The number of parameters this function expects. Used to ensure that .call
  // handles a mismatch between number of parameters and arguments. This will
  // only be set for fns, and not ObjFns that represent methods or scripts.
  int arity = 0;

  VmPtr<FnDebug> debug;

  ObjFn(GoldcrestVM* vm, ObjModule* module, int maxSlots, VmPtr<FnDebug> debug)
    : Obj(TYPE), code(vm), constants(vm), module(module), maxSlots(maxSlots),
      debug(std::move(debug)) {}

  // Creates a new empty function. Before being used, it must have code,
  // constants, etc. added to it.
  static ObjFn* create(GoldcrestVM* vm, ObjModule* module, int maxSlots);

  void setName(std::string_view name);
};

// An instance of a first-class function and the environment it has closed over.
// Unlike [ObjFn], this has captured the upvalues that the function accesses.
struct ObjClosure : Obj
{
  static constexpr ObjType TYPE = ObjType::Closure;

  // The function that this closure is an instance of.
  ObjFn* fn;

  // The upvalues this function has closed over.
  ObjUpvalue* upvalues[FLEXIBLE_ARRAY];

  explicit ObjClosure(ObjFn* fn) : Obj(TYPE), fn(fn) {}

  // Creates a new closure that invokes [fn]. Allocates room for its upvalues,
  // but assumes outside code will populate it.
  static ObjClosure* create(GoldcrestVM* vm, ObjFn* fn);
};

struct CallFrame
{
  // Pointer to the current (really next-to-be-executed) instruction in the
  // function's bytecode.
  uint8_t* ip;

  // The closure being executed.
  ObjClosure* closure;

  // Pointer to the first stack slot used by this call frame. This will contain
  // the receiver, followed by the function's parameters, then local variables
  // and temporaries.
  Value* stackStart;
};

// Tracks how this fiber has been invoked, aside from the ways that can be
// detected from the state of other fields in the fiber.
enum class FiberState
{
  // The fiber is being run from another fiber using a call to `try()`.
  Try,

  // The fiber was directly invoked by `runInterpreter()`. This means it's the
  // initial fiber used by [goldcrest::Vm::call] or [goldcrest::Vm::interpret].
  Root,

  // The fiber is invoked some other way. If [caller] is `nullptr` then the fiber
  // was invoked using `call()`. If [numFrames] is zero, then the fiber has
  // finished running and is done. If [numFrames] is one and that frame's `ip`
  // points to the first byte of code, the fiber has not been started yet.
  Other
};

struct ObjFiber : Obj
{
  static constexpr ObjType TYPE = ObjType::Fiber;

  // The stack of value slots. This is used for holding local variables and
  // temporaries while the fiber is executing. It is heap-allocated and grown
  // as needed.
  VmArray<Value> stack;

  // A pointer to one past the top-most value on the stack.
  Value* stackTop;

  // The stack of call frames. This is a dynamic array that grows as needed but
  // never shrinks.
  VmArray<CallFrame> frames;

  // The number of allocated slots in the stack array.
  int stackCapacity;

  // The number of [frames] allocated.
  int frameCapacity;

  // The number of frames currently in use in [frames].
  int numFrames = 0;

  // Next to the numbers, for there to be no gap: a fiber that takes more memory
  // is measurably slower to create.
  FiberState state = FiberState::Other;

  // Pointer to the first node in the linked list of open upvalues that are
  // pointing to values still on the stack. The head of the list will be the
  // upvalue closest to the top of the stack, and then the list works downwards.
  ObjUpvalue* openUpvalues = nullptr;

  // The fiber that ran this one. If this fiber is yielded, control will resume
  // to this one. May be `nullptr`.
  ObjFiber* caller = nullptr;

  // If the fiber failed because of a runtime error, this will contain the
  // error object. Otherwise, it will be null.
  Value error = NULL_VAL;

  ObjFiber(VmArray<Value> stack, int stackCapacity,
           VmArray<CallFrame> frames, int frameCapacity)
    : Obj(TYPE), stack(std::move(stack)), stackTop(this->stack.get()),
      frames(std::move(frames)), stackCapacity(stackCapacity),
      frameCapacity(frameCapacity) {}

  // Creates a new fiber that will invoke [closure], or nothing yet if that is
  // nullptr.
  static ObjFiber* create(GoldcrestVM* vm, ObjClosure* closure);

  bool hasError() const { return !error.isNull(); }

  // The number of values on the stack.
  int stackSize() const { return static_cast<int>(stackTop - stack.get()); }

  // The innermost call.
  CallFrame& topFrame() { return frames[numFrames - 1]; }

  // Whether this fiber waits for [other], or for one that waits for it.
  bool isWaitingFor(const ObjFiber* other) const
  {
    while (other != nullptr && other != this) other = other->caller;
    return other == this;
  }

  // Returns the fiber to go back to from this one, which forgets it. That is
  // `nullptr` if there is none, or if it did not wait until now: something has
  // transferred to it, and it has ended since.
  ObjFiber* takeCaller()
  {
    ObjFiber* taken = std::exchange(caller, nullptr);
    if (taken == nullptr || taken->numFrames == 0 || taken->hasError())
    {
      return nullptr;
    }
    return taken;
  }

  // Ensures the stack has at least [needed] slots.
  void ensureStack(int needed)
  {
    if (stackCapacity < needed) growStack(needed);
  }

  // Adds a new [CallFrame] invoking [closure] whose stack starts at
  // [stackStart].
  void pushFrame(ObjClosure* closure, Value* stackStart)
  {
    // The caller should have ensured we already have enough capacity.
    ASSERT(frameCapacity > numFrames, "No memory for call frame.");

    frames[numFrames++] = {closure->fn->code.data, closure, stackStart};
  }

  // Pushes [closure] onto the callstack to invoke it. Expects [numArgs]
  // arguments (including the receiver) to be on the top of the stack already.
  void call(ObjClosure* closure, int numArgs)
  {
    if (numFrames == frameCapacity) growFrames();
    ensureStack(stackSize() + closure->fn->maxSlots);

    pushFrame(closure, stackTop - numArgs);
  }

private:
  // Makes room for more calls.
  void growFrames();

  // Makes the stack larger, with at least [needed] slots. It moves, and so does
  // what points into it.
  void growStack(int needed);
};

enum class MethodType
{
  // A primitive method implemented in C in the VM. Unlike foreign methods,
  // this can directly manipulate the fiber's stack.
  Primitive,

  // A primitive that handles .call on Fn.
  FunctionCall,

  // A externally-defined C method.
  Foreign,

  // A normal user-defined method.
  Block,

  // No method for the given symbol.
  None
};

struct Method
{
  MethodType type = MethodType::None;

  // The method function itself. The [type] determines which field of the union
  // is used.
  union
  {
    Primitive primitive;
    goldcrest::ForeignMethod foreign;
    ObjClosure* closure;
  } as = {};

  Method() = default;
  Method(Primitive primitive, MethodType type)
    : type(type), as{.primitive = primitive} {}
  explicit Method(goldcrest::ForeignMethod foreign)
    : type(MethodType::Foreign), as{.foreign = foreign} {}
  explicit Method(ObjClosure* closure)
    : type(MethodType::Block), as{.closure = closure} {}
};

using MethodBuffer = Buffer<Method>;

struct ObjClass : Obj
{
  static constexpr ObjType TYPE = ObjType::Class;

  ObjClass* superclass = nullptr;

  // The number of fields needed for an instance of this class, including all
  // of its superclass fields.
  int numFields;

  // The table of methods that are defined in or inherited by this class.
  // Methods are called by symbol, and the symbol directly maps to an index in
  // this table. This makes method calls fast at the expense of empty cells in
  // the list for methods the class doesn't support.
  //
  // You can think of it as a hash table that never has collisions but has a
  // really low load factor. Since methods are pretty small (just a type and a
  // pointer), this should be a worthwhile trade-off.
  MethodBuffer methods;

  // The name of the class.
  ObjString* name;

  // For a foreign class, what makes and finalizes its objects. Either may be
  // missing.
  goldcrest::ForeignClass foreign;

  // The ClassAttribute for the class, if any
  Value attributes = NULL_VAL;

  ObjClass(GoldcrestVM* vm, int numFields, ObjString* name)
    : Obj(TYPE), numFields(numFields), methods(vm), name(name) {}

  // Creates a new "raw" class. It has no metaclass or superclass whatsoever.
  // This is only used for bootstrapping the initial Object and Class classes,
  // which are a little special.
  static ObjClass* createRaw(GoldcrestVM* vm, int numFields, ObjString* name);

  // Creates a new class as well as its associated metaclass.
  static ObjClass* create(GoldcrestVM* vm, ObjClass* superclass, int numFields,
                          ObjString* name);

  // Makes [superclass] the superclass of this, which inherits its methods. This
  // should be called before any methods are defined on this class.
  void bindSuperclass(ObjClass* superclass);

  void bindMethod(int symbol, Method method);
};

struct ObjForeign : Obj
{
  static constexpr ObjType TYPE = ObjType::Foreign;

  // What to call with [data] when the object is collected, or nullptr. Its class
  // may be gone by then.
  goldcrest::Finalizer finalize;

  uint8_t data[FLEXIBLE_ARRAY];

  explicit ObjForeign(goldcrest::Finalizer finalize) : Obj(TYPE), finalize(finalize) {}

  // Creates a new object of the given [classObj] with [size] bytes of data, all
  // zero.
  static ObjForeign* create(GoldcrestVM* vm, ObjClass* classObj, size_t size);
};

struct ObjInstance : Obj
{
  static constexpr ObjType TYPE = ObjType::Instance;

  Value fields[FLEXIBLE_ARRAY];

  ObjInstance() : Obj(TYPE) {}

  // Creates a new instance of the given [classObj].
  static ObjInstance* create(GoldcrestVM* vm, ObjClass* classObj);
};

struct ObjList : Obj
{
  static constexpr ObjType TYPE = ObjType::List;

  // The elements in the list.
  ValueBuffer elements;

  explicit ObjList(GoldcrestVM* vm) : Obj(TYPE), elements(vm) {}

  // Creates a new list with [numElements] elements (which are left
  // uninitialized.)
  static ObjList* create(GoldcrestVM* vm, uint32_t numElements = 0);

  // Inserts [value] at [index], shifting down the other elements.
  void insert(uint32_t index, Value value);

  // Removes and returns the element at [index].
  Value removeAt(uint32_t index);

  // Searches for [value], returns the index or -1 if not found.
  int indexOf(Value value) const;

  // [index] as an index in a list of [count] elements, or -1 if it is not an
  // integer from 0 up to that.
  static int indexFrom(Value index, int count)
  {
    if (!index.isNum()) return -1;

    const double number = index.asNum();
    if (!(number >= 0 && number < count)) return -1;

    const int integer = static_cast<int>(number);
    return integer == number ? integer : -1;
  }
};

struct ObjRange : Obj
{
  static constexpr ObjType TYPE = ObjType::Range;

  // The beginning of the range.
  double from;

  // The end of the range. May be greater or less than [from].
  double to;

  // True if [to] is included in the range.
  bool isInclusive;

  ObjRange(double from, double to, bool isInclusive)
    : Obj(TYPE), from(from), to(to), isInclusive(isInclusive) {}

  static ObjRange* create(GoldcrestVM* vm, double from, double to,
                          bool isInclusive);

  // The first number of the range and the one after [iterator], which are its
  // iterators too, or false when there is none.
  Value iterate() const
  {
    if (from == to && !isInclusive) return FALSE_VAL;
    return Value(from);
  }
  Value iterate(double iterator) const
  {
    if (from == to && !isInclusive) return FALSE_VAL;

    // Iterate towards [to] from [from].
    const double next = from < to ? iterator + 1 : iterator - 1;
    const bool isPast = from < to ? next > to : next < to;
    if (isPast || (!isInclusive && next == to)) return FALSE_VAL;
    return Value(next);
  }
};

struct MapEntry
{
  // The entry's key, or UNDEFINED_VAL if the entry was removed.
  Value key;

  // The value associated with the key.
  Value value;
};

// A hash table mapping keys to values, in the order the keys were added.
//
// The entries are in an array one after another as they came. The hash table
// has the place of each in that array. It uses open addressing, and an empty slot
// is NO_ENTRY. A small map has no hash table: its few entries are compared one by
// one.
//
// A removed entry stays where it is, with UNDEFINED_VAL for a key, and so does
// its slot: a probe goes on past it, because the desired key may be found after
// it if the key that was removed was part of a prior collision. Nothing moves
// when a key is removed or its value is changed, so a script may do either to a
// map it is iterating over.
//
// When a key is added and there is no room, both arrays are made anew, without
// the removed entries, in the size that fits those left. That is also how a map
// that lost most of its keys gets smaller.
struct ObjMap : Obj
{
  static constexpr ObjType TYPE = ObjType::Map;

  // A slot that has no entry.
  static constexpr uint32_t NO_ENTRY = UINT32_MAX;

  // The number of entries there is room for.
  uint32_t room = 0;

  // The number of slots in the hash table: a power of two, or zero when the map
  // has none.
  uint32_t numSlots = 0;

  // The number of keys in the map.
  uint32_t count = 0;

  // The number of entries in use, the removed ones among them.
  uint32_t used = 0;

  // The entries before this one are all removed.
  uint32_t first = 0;

  // The entries: the first [used] of [room].
  VmArray<MapEntry> entries;

  // The hash table: the indexes of the entries.
  VmArray<uint32_t> slots;

  explicit ObjMap(GoldcrestVM* vm)
    : Obj(TYPE), entries(nullptr, {vm}), slots(nullptr, {vm}) {}

  // Creates a new empty map.
  static ObjMap* create(GoldcrestVM* vm);

  // Whether [key] may be one: an immutable value or a class. See validateKey() for
  // a runtime error.
  static bool isValidKey(Value key);

  // Looks up [key]. If found, returns the value. Otherwise, returns
  // `UNDEFINED_VAL`.
  Value get(Value key) const;

  // Associates [key] with [value].
  void set(Value key, Value value);

  // Removes [key], if present. Returns the value for the key if found or
  // `NULL_VAL` otherwise.
  Value remove(Value key);

  void clear();

private:
  // The index of the entry of [key], or NO_ENTRY. When the map has a hash table,
  // [slot] becomes the key's slot: the one with that entry, or the empty one
  // where it belongs.
  uint32_t findEntry(Value key, uint32_t* slot) const;

  // Makes the arrays anew, without the entries that were removed and with room
  // for about twice as many as are left.
  void rebuild();
};

#endif
