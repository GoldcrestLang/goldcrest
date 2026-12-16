#ifndef goldcrest_vm_h
#define goldcrest_vm_h

#include "goldcrest_common.h"
#include "goldcrest_compiler.h"
#include "goldcrest_heap.h"
#include "goldcrest_value.h"
#include "goldcrest_utils.h"

// The instructions. Not a scoped enum: those that differ by an operand come one
// after another, and are told apart by arithmetic.
enum Code : uint8_t
{
  #define OPCODE(name, _) CODE_##name,
  #include "goldcrest_opcodes.h"
  #undef OPCODE
};

// The methods that have an instruction of their own, in the order of those from
// CODE_ADD on. They are the first symbols in the method table.
//
// Such an instruction does at once what the method does for numbers, lists, maps
// and ranges. That is safe, because a script cannot change those classes or
// inherit from them. For anything else, and to report an error, it calls the
// method.
inline constexpr std::string_view DIRECT_METHODS[] = {
  "+(_)", "-(_)", "*(_)", "/(_)", "<(_)", ">(_)", "<=(_)", ">=(_)",
  "==(_)", "!=(_)", "[_]", "iterate(_)", "iteratorValue(_)"
};

static_assert(std::size(DIRECT_METHODS) == CODE_ITERATOR_VALUE - CODE_ADD + 1);

// A handle to a value, basically just a linked list of extra GC roots.
//
// Note that even non-heap-allocated values can be stored here.
struct GoldcrestHandle
{
  Value value;

  GoldcrestHandle* prev;
  GoldcrestHandle* next;
};

// Keeps an object from being collected while it is in scope: something new, say,
// that nothing refers to yet. The roots of a VM are a list, the innermost first.
class Root
{
public:
  Root(GoldcrestVM* vm, Obj* object);
  Root(GoldcrestVM* vm, Value value);
  ~Root();

  Root(const Root&) = delete;
  Root& operator=(const Root&) = delete;

private:
  friend struct GoldcrestVM;

  GoldcrestVM* vm_;
  Obj* object_;
  Root* outer_;
};

struct GoldcrestVM
{
  ObjClass* boolClass = nullptr;
  ObjClass* classClass = nullptr;
  ObjClass* fiberClass = nullptr;
  ObjClass* fnClass = nullptr;
  ObjClass* listClass = nullptr;
  ObjClass* mapClass = nullptr;
  ObjClass* nullClass = nullptr;
  ObjClass* numClass = nullptr;
  ObjClass* objectClass = nullptr;
  ObjClass* rangeClass = nullptr;
  ObjClass* stringClass = nullptr;

  // The fiber that is currently running.
  ObjFiber* fiber = nullptr;

  // The loaded modules. Each key is an ObjString (except for the main module,
  // whose key is null) for the module's name and the value is the ObjModule
  // for the module.
  ObjMap* modules = nullptr;

  // The most recently imported module. More specifically, the module whose
  // code has most recently finished executing.
  //
  // Not treated like a GC root since the module is already in [modules].
  ObjModule* lastModule = nullptr;

  // Memory management data:

  // The number of bytes that are known to be currently allocated. Includes all
  // memory that was proven live after the last GC, as well as any new bytes
  // that were allocated since then. Does *not* include bytes for objects that
  // were freed since the last GC.
  size_t bytesAllocated = 0;

  // The number of total allocated bytes that will trigger the next GC.
  size_t nextGC;

  // The "gray" set for the garbage collector. This is the stack of unprocessed
  // objects while a garbage collection pass is in process.
  Obj** gray;
  int grayCount = 0;
  int grayCapacity;

  // The innermost temporary root. See [Root].
  Root* roots = nullptr;

  // Pointer to the first node in the linked list of active handles or nullptr if
  // there are none.
  GoldcrestHandle* handles = nullptr;

  // Pointer to the bottom of the range of stack slots available for use from
  // the host. During a foreign method, this will be in the stack of the fiber
  // that is executing a method.
  //
  // If not in a foreign method, this is initially nullptr. If the user requests
  // slots by calling [goldcrest::Vm::ensureSlots], a stack is created and this
  // is initialized.
  Value* apiStack = nullptr;

  // All the objects.
  Heap heap;

  // Loop iterations and calls left until [goldcrest::Options::interrupt] is
  // called.
  int interruptCountdown = INTERRUPT_INTERVAL;

  // Compiler and debugger data:

  // The compiler that is currently compiling code. This is used so that heap
  // allocated objects used by the compiler can be found if a GC is kicked off
  // in the middle of a compile.
  Compiler* compiler = nullptr;

  // There is a single global symbol table for all method names on all classes.
  // Method calls are dispatched directly by index in this table.
  SymbolTable methodNames;

  // What the host sees of this, and what it asked for.
  goldcrest::Vm& host;
  goldcrest::Options options;

  GoldcrestVM(goldcrest::Vm& host, goldcrest::Options options);
  ~GoldcrestVM();

  // The symbol of the method called [name], a new one if need be.
  int methodSymbol(std::string_view name) { return methodNames.ensure(name); }

  // Returns the class of [value]. It is critical that this be inlined.
  ObjClass* classOf(Value value) const
  {
    if (value.isNum()) return numClass;
    if (value.isObj()) return value.asObj()->classObj;

    switch (value.tag())
    {
      case Value::Tag::False:     return boolClass;
      case Value::Tag::NaN:       return numClass;
      case Value::Tag::Null:      return nullClass;
      case Value::Tag::True:      return boolClass;
      case Value::Tag::Undefined: UNREACHABLE();
    }

    UNREACHABLE();
    return nullptr;
  }

  // Creates a new [GoldcrestHandle] for [value].
  GoldcrestHandle* makeHandle(Value value);

  // Frees [handle], which can no longer be used.
  void releaseHandle(GoldcrestHandle* handle);

  // Looks up the previously loaded module with [name]: a string, or null for the
  // core module.
  //
  // Returns nullptr if no module with that name has been loaded.
  ObjModule* findModule(Value name) const;

  // Compiles [source] in the context of the module called [moduleName], which is
  // made if need be, and wraps it in a closure that can execute it.
  //
  // Returns nullptr if a compile error occurred.
  ObjClosure* compileSource(Value moduleName, const char* source,
                            bool isExpression, bool printErrors);

  // Runs [source] in a new fiber in the context of the module called
  // [moduleName].
  goldcrest::Result interpret(Value moduleName, const char* source);

  // Runs [fiber] until it, and whatever it calls, is done.
  goldcrest::Result run(ObjFiber* fiber);

  // The call [index] away from the innermost one of the current fiber, or nullopt
  // for one that a script's author has no source of.
  std::optional<goldcrest::Frame> frame(int index) const;

  // The number of slots the host has: see [goldcrest::Vm].
  int slotCount() const
  {
    if (apiStack == nullptr) return 0;
    return static_cast<int>(fiber->stackTop - apiStack);
  }

  // One of those slots.
  Value& slot(int index)
  {
    ASSERT(index >= 0, "Slot cannot be negative.");
    ASSERT(index < slotCount(), "Not that many slots.");
    return apiStack[index];
  }

  // The object in a slot, which has to be a [T].
  template <typename T>
  T* slotAs(int index)
  {
    ASSERT(slot(index).is<T>(), "Slot must hold an object of another type.");
    return slot(index).as<T>();
  }

  // Counts [newBytes] about to be allocated, and collects garbage first if it is
  // time to.
  void countBytes(size_t newBytes);

  void collectGarbage();

  // Mark an object, a value or all the values in a buffer as reachable and still
  // in use. This should only be called during the mark phase of a garbage
  // collection.
  void mark(Obj* obj);
  void mark(Value value);
  void mark(const ValueBuffer& buffer);

private:
  // Processes every object in the gray stack until all reachable objects have
  // been marked. After that, all objects are either white (freeable) or black
  // (in use and fully traversed).
  void markReachable();
};

// A generic allocation function that handles all explicit memory management.
// It's used like so:
//
// - To allocate new memory, [memory] is nullptr and [oldSize] is zero. It should
//   return the allocated memory or nullptr on failure.
//
// - To attempt to grow an existing allocation, [memory] is the memory,
//   [oldSize] is its previous size, and [newSize] is the desired size.
//   It should return [memory] if it was able to grow it in place, or a new
//   pointer if it had to move it.
//
// - To shrink memory, [memory], [oldSize], and [newSize] are the same as above
//   but it will always return [memory].
//
// - To free memory, [memory] will be the memory to free and [newSize] and
//   [oldSize] will be zero. It should return nullptr.
void* goldcrestReallocate(GoldcrestVM* vm, void* memory, size_t oldSize,
                        size_t newSize);

inline Root::Root(GoldcrestVM* vm, Obj* object)
  : vm_(vm), object_(object), outer_(vm->roots)
{
  vm->roots = this;
}

inline Root::Root(GoldcrestVM* vm, Value value)
  : Root(vm, value.isObj() ? value.asObj() : nullptr) {}

inline Root::~Root() { vm_->roots = outer_; }

// Returns `true` if [name] is a local variable name (starts with a lowercase
// letter).
inline bool goldcrestIsLocalName(std::string_view name)
{
  return !name.empty() && name[0] >= 'a' && name[0] <= 'z';
}

#endif
