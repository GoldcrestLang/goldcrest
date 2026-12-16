#include <algorithm>
#include <new>
#include <string_view>

#include "goldcrest.hpp"
#include "goldcrest_common.h"
#include "goldcrest_compiler.h"
#include "goldcrest_core.h"
#include "goldcrest_debug.h"
#include "goldcrest_hints.h"
#include "goldcrest_primitive.h"
#include "goldcrest_vm.h"

#if GOLDCREST_OPT_META
  #include "goldcrest_opt_meta.h"
#endif
#if GOLDCREST_OPT_RANDOM
  #include "goldcrest_opt_random.h"
#endif

#if GOLDCREST_DEBUG_TRACE_MEMORY || GOLDCREST_DEBUG_TRACE_GC
  #include <ctime>
  #include <cstdio>
#endif

GoldcrestVM::GoldcrestVM(goldcrest::Vm& host, goldcrest::Options given)
  : heap(given), methodNames(this), host(host), options(std::move(given))
{
  // TODO: Should we allocate and free this during a GC?
  // TODO: Tune this.
  grayCapacity = 4;
  gray = static_cast<Obj**>(options.reallocate(
      nullptr, grayCapacity * sizeof(Obj*), options.host));
  nextGC = options.initialHeapSize;

  for (std::string_view method : DIRECT_METHODS)
  {
    methodNames.add(method);
  }

  modules = ObjMap::create(this);
  goldcrestInitializeCore(this);
}

GoldcrestVM::~GoldcrestVM()
{
  // Free all of the GC objects.
  heap.sweep([](Obj* obj)
  {
    obj->destroy();
    return false;
  }, 0);

  // Free up the GC gray set.
  options.reallocate(gray, 0, options.host);

  // Tell the user if they didn't free any handles. We don't want to just free
  // them here because the host app may still have pointers to them that they
  // may try to use. Better to tell them about the bug early.
  ASSERT(handles == nullptr, "All handles have not been released.");
}

void GoldcrestVM::collectGarbage()
{
#if GOLDCREST_DEBUG_TRACE_MEMORY || GOLDCREST_DEBUG_TRACE_GC
  printf("-- gc --\n");

  size_t before = bytesAllocated;
  double startTime = (double)clock() / CLOCKS_PER_SEC;
#endif

  // Mark all reachable objects.

  // Reset this. As we mark objects, their size will be counted again so that
  // we can track how much memory is in use without needing to know the size
  // of each *freed* object.
  //
  // This is important because when freeing an unmarked object, we don't always
  // know how much memory it is using. For example, when freeing an instance,
  // we need to know its class to know how big it is, but its class may have
  // already been freed.
  bytesAllocated = 0;

  mark(modules);

  // Temporary roots.
  for (Root* root = roots; root != nullptr; root = root->outer_)
  {
    mark(root->object_);
  }

  // The current fiber.
  mark(fiber);

  // The handles.
  for (GoldcrestHandle* handle = handles;
       handle != nullptr;
       handle = handle->next)
  {
    mark(handle->value);
  }

  // Any object the compiler is using (if there is one).
  if (compiler != nullptr) goldcrestMarkCompiler(this, compiler);

  // Method names.
  methodNames.mark();

  // Now that we have grayed the roots, do a depth-first search over all of the
  // reachable objects.
  markReachable();

  // Calculate the next gc point, this is the current allocation plus
  // a configured percentage of the current allocation.
  nextGC = bytesAllocated + ((bytesAllocated * options.heapGrowthPercent) / 100);
  if (nextGC < options.minHeapSize) nextGC = options.minHeapSize;

  // Collect the white objects. What there is room for until the next collection
  // can stay allocated.
  heap.sweep([](Obj* obj)
  {
    if (!obj->isDark)
    {
      // This object wasn't reached.
      obj->destroy();
      return false;
    }

    // This object was reached, so unmark it (for the next GC).
    obj->isDark = false;
    return true;
  }, nextGC - bytesAllocated);

#if GOLDCREST_DEBUG_TRACE_MEMORY || GOLDCREST_DEBUG_TRACE_GC
  double elapsed = ((double)clock() / CLOCKS_PER_SEC) - startTime;
  // Explicit cast because size_t has different sizes on 32-bit and 64-bit and
  // we need a consistent type for the format string.
  printf("GC %lu before, %lu after (%lu collected), next at %lu. Took %.3fms.\n",
         (unsigned long)before,
         (unsigned long)bytesAllocated,
         (unsigned long)(before - bytesAllocated),
         (unsigned long)nextGC,
         elapsed*1000.0);
#endif
}

void GoldcrestVM::countBytes(size_t newBytes)
{
  bytesAllocated += newBytes;

  if (GOLDCREST_DEBUG_GC_STRESS || bytesAllocated > nextGC)
  {
    collectGarbage();
  }
}

void* goldcrestReallocate(GoldcrestVM* vm, void* memory, size_t oldSize,
                        size_t newSize)
{
#if GOLDCREST_DEBUG_TRACE_MEMORY
  // Explicit cast because size_t has different sizes on 32-bit and 64-bit and
  // we need a consistent type for the format string.
  printf("reallocate %p %lu -> %lu\n",
         memory, (unsigned long)oldSize, (unsigned long)newSize);
#endif

  // If new bytes are being allocated, add them to the total count. If objects
  // are being completely deallocated, we don't track that (since we don't
  // track the original size). Instead, that will be handled while marking
  // during the next GC.
  //
  // Since collecting calls this function to free things, make sure we don't
  // recurse.
  if (newSize > 0) vm->countBytes(newSize - oldSize);
  else vm->bytesAllocated -= oldSize;

  return vm->options.reallocate(memory, newSize, vm->options.host);
}

// Captures the local variable [local] into an [Upvalue]. If that local is
// already in an upvalue, the existing one will be used. (This is important to
// ensure that multiple closures closing over the same variable actually see
// the same variable.) Otherwise, it will create a new open upvalue and add it
// the fiber's list of upvalues.
NOINLINE
static ObjUpvalue* captureUpvalue(GoldcrestVM* vm, ObjFiber* fiber, Value* local)
{
  // If there are no open upvalues at all, we must need a new one.
  if (fiber->openUpvalues == nullptr)
  {
    fiber->openUpvalues = ObjUpvalue::create(vm, fiber, local);
    return fiber->openUpvalues;
  }

  ObjUpvalue* prevUpvalue = nullptr;
  ObjUpvalue* upvalue = fiber->openUpvalues;

  // Walk towards the bottom of the stack until we find a previously existing
  // upvalue or pass where it should be.
  while (upvalue != nullptr && upvalue->value > local)
  {
    prevUpvalue = upvalue;
    upvalue = upvalue->nextOpen;
  }

  // Found an existing upvalue for this local.
  if (upvalue != nullptr && upvalue->value == local) return upvalue;

  // We've walked past this local on the stack, so there must not be an
  // upvalue for it already. Make a new one and link it in in the right
  // place to keep the list sorted.
  ObjUpvalue* createdUpvalue = ObjUpvalue::create(vm, fiber, local);
  if (prevUpvalue == nullptr)
  {
    // The new one is the first one in the list.
    fiber->openUpvalues = createdUpvalue;
  }
  else
  {
    prevUpvalue->nextOpen = createdUpvalue;
  }

  createdUpvalue->nextOpen = upvalue;
  return createdUpvalue;
}

// Closes any open upvalues that have been created for stack slots at [last]
// and above.
static void closeUpvalues(ObjFiber* fiber, Value* last)
{
  while (fiber->openUpvalues != nullptr &&
         fiber->openUpvalues->value >= last)
  {
    ObjUpvalue* upvalue = fiber->openUpvalues;

    // Move the value into the upvalue itself and point the upvalue to it.
    upvalue->closed = *upvalue->value;
    upvalue->value = &upvalue->closed;
    upvalue->fiber = nullptr;

    // Remove it from the open upvalue list.
    fiber->openUpvalues = upvalue->nextOpen;
  }
}

// Looks up a foreign method in [moduleName] on [className] with [signature].
//
// This will try what the host bound first, then its foreign method binder. If
// that fails, it falls back to handling the built-in modules.
static goldcrest::ForeignMethod findForeignMethod(GoldcrestVM* vm,
                                                std::string_view moduleName,
                                                std::string_view className,
                                                bool isStatic,
                                                std::string_view signature)
{
  for (const goldcrest::BoundClass& bound : vm->options.classes)
  {
    if (!isStatic || bound.module != moduleName || bound.name != className)
    {
      continue;
    }

    for (const goldcrest::Binding& method : bound.methods)
    {
      if (signature == method.signature) return method.fn;
    }
  }

  if (vm->options.foreignMethod)
  {
    const goldcrest::ForeignMethod method =
        vm->options.foreignMethod(moduleName, className, isStatic, signature);
    if (method != nullptr) return method;
  }

  // If the host didn't provide it, see if it's an optional one.
#if GOLDCREST_OPT_META
  if (moduleName == "meta") return goldcrestMetaForeignMethod(signature);
#endif
#if GOLDCREST_OPT_RANDOM
  if (moduleName == "random") return goldcrestRandomForeignMethod(signature);
#endif

  return nullptr;
}

// Defines [methodValue] as a method on [classObj].
//
// Handles both foreign methods where [methodValue] is a string containing the
// method's signature and Goldcrest methods where [methodValue] is a function.
//
// Aborts the current fiber if the method is a foreign method that could not be
// found.
NOINLINE
static void bindMethod(GoldcrestVM* vm, int methodType, int symbol,
                       ObjModule* module, ObjClass* classObj, Value methodValue)
{
  const std::string_view className = classObj->name->text();
  bool isStatic = methodType == CODE_METHOD_STATIC;
  if (isStatic) classObj = classObj->classObj;

  if (methodValue.is<ObjString>())
  {
    const goldcrest::ForeignMethod foreign = findForeignMethod(
        vm, module->name->text(), className, isStatic,
        methodValue.as<ObjString>()->text());
    if (foreign == nullptr)
    {
      fail(vm, "Could not find foreign method '{}' for class {} in module '{}'.",
           methodValue, classObj->name, module->name);
      return;
    }

    classObj->bindMethod(symbol, Method(foreign));
  }
  else
  {
    ObjClosure* closure = methodValue.as<ObjClosure>();

    // Patch up the bytecode now that we know the superclass.
    goldcrestBindMethodCode(classObj, closure->fn);
    classObj->bindMethod(symbol, Method(closure));
  }
}

static void callForeign(GoldcrestVM* vm, ObjFiber* fiber,
                        goldcrest::ForeignMethod foreign, int numArgs)
{
  ASSERT(vm->apiStack == nullptr, "Cannot already be in foreign call.");
  vm->apiStack = fiber->stackTop - numArgs;

  foreign(vm->host);

  // Discard the stack slots for the arguments and temporaries but leave one
  // for the result.
  fiber->stackTop = vm->apiStack + 1;

  vm->apiStack = nullptr;
}

// Handles the current fiber having aborted because of an error.
//
// Walks the call chain of fibers, aborting each one until it hits a fiber that
// handles the error. If none do, tells the VM to stop.
NOINLINE
static void runtimeError(GoldcrestVM* vm)
{
  ASSERT(vm->fiber->hasError(), "Should only call this after an error.");

  ObjFiber* current = vm->fiber;
  Value error = current->error;

  while (current != nullptr)
  {
    // Every fiber along the call chain gets aborted with the same error.
    current->error = error;

    // Unhook the caller, since we will never resume and return to it.
    ObjFiber* caller = current->takeCaller();

    // If the caller ran this fiber using "try", give it the error and stop.
    if (current->state == FiberState::Try && caller != nullptr)
    {
      // Make the caller's try method return the error message.
      caller->stackTop[-1] = error;
      vm->fiber = caller;
      return;
    }

    current = caller;
  }

  // If we got here, nothing caught the error, so show the stack trace.
  goldcrestDebugPrintStackTrace(vm);
  vm->fiber = nullptr;
  vm->apiStack = nullptr;
}

// Aborts the current fiber with an appropriate method not found error for a
// method with [symbol] on [classObj], called on [receiver].
NOINLINE
static void methodNotFound(GoldcrestVM* vm, ObjClass* classObj, Value receiver,
                           int symbol)
{
  std::string_view signature = vm->methodNames[symbol]->text();
  fail(vm, "{} does not implement '{}'.{}", classObj->name, signature,
       goldcrestMethodHint(vm, classObj, receiver, signature).text());
}

ObjModule* GoldcrestVM::findModule(Value name) const
{
  const Value module = modules->get(name);
  return module.isUndefined() ? nullptr : module.as<ObjModule>();
}

ObjClosure* GoldcrestVM::compileSource(Value moduleName, const char* source,
                                     bool isExpression, bool printErrors)
{
  Root nameRoot(this, moduleName);

  // See if the module has already been loaded.
  ObjModule* module = findModule(moduleName);
  if (module == nullptr)
  {
    module = ObjModule::create(this, moduleName.as<ObjString>());

    // It's possible for the set() below to resize the modules map,
    // and trigger a GC while doing so. When this happens it will collect
    // the module we've just created. Once in the map it is safe.
    Root moduleRoot(this, module);

    // Store it in the VM's module registry so we don't load the same module
    // multiple times.
    modules->set(moduleName, Value(module));

    // Implicitly import the core module.
    ObjModule* coreModule = findModule(NULL_VAL);
    for (int i = 0; i < coreModule->variables.count; i++)
    {
      module->define(coreModule->variableNames[i]->text(),
                     coreModule->variables[i]);
    }
  }

  ObjFn* fn = goldcrestCompile(this, module, source, isExpression, printErrors);
  if (fn == nullptr)
  {
    // TODO: Should we still store the module even if it didn't compile?
    return nullptr;
  }

  // Functions are always wrapped in closures.
  Root fnRoot(this, fn);
  return ObjClosure::create(this, fn);
}

// Verifies that [superclassValue] is a valid object to inherit from. That
// means it must be a class and cannot be the class of any built-in type.
//
// Also validates that it doesn't result in a class with too many fields and
// the other limitations foreign classes have.
//
// Returns true if it is. If not, reports an error and returns false.
static bool validateSuperclass(GoldcrestVM* vm, Value name, Value superclassValue,
                                int numFields)
{
  // Make sure the superclass is a class.
  if (!superclassValue.is<ObjClass>())
  {
    return fail(vm, "Class '{}' cannot inherit from a non-class object.",
                name);
  }

  // Make sure it doesn't inherit from a sealed built-in type. Primitive methods
  // on these classes assume the instance is one of the other Obj___ types and
  // will fail horribly if it's actually an ObjInstance.
  ObjClass* superclass = superclassValue.as<ObjClass>();
  if (superclass == vm->classClass ||
      superclass == vm->fiberClass ||
      superclass == vm->fnClass || // Includes ObjType::Closure.
      superclass == vm->listClass ||
      superclass == vm->mapClass ||
      superclass == vm->rangeClass ||
      superclass == vm->stringClass ||
      superclass == vm->boolClass ||
      superclass == vm->nullClass ||
      superclass == vm->numClass)
  {
    return fail(vm, "Class '{}' cannot inherit from built-in class '{}'.",
                name, superclass->name);
  }

  if (superclass->numFields == -1)
  {
    return fail(vm, "Class '{}' cannot inherit from foreign class '{}'.",
                name, superclass->name);
  }

  if (numFields == -1 && superclass->numFields > 0)
  {
    return fail(vm,
                "Foreign class '{}' may not inherit from a class with fields.",
                name);
  }

  if (superclass->numFields + numFields > MAX_FIELDS)
  {
    return fail(vm,
        "Class '{}' may not have more than 255 fields, including inherited "
        "ones.", name);
  }

  return true;
}

static void bindForeignClass(GoldcrestVM* vm, ObjClass* classObj,
                             ObjModule* module)
{
  const std::string_view moduleName = module->name->text();
  goldcrest::ForeignClass& foreign = classObj->foreign;

  // Check the optional built-in module last so the host can override it.
  if (vm->options.foreignClass)
  {
    foreign = vm->options.foreignClass(moduleName, classObj->name->text());
  }

#if GOLDCREST_OPT_RANDOM
  if (foreign.allocate == nullptr && moduleName == "random")
  {
    foreign = goldcrestRandomForeignClass();
  }
#endif
}

// Completes the process for creating a new class.
//
// The class attributes instance and the class itself should be on the
// top of the fiber's stack.
//
// This process handles moving the attribute data for a class from
// compile time to runtime, since it now has all the attributes associated
// with a class, including for methods.
NOINLINE
static void endClass(GoldcrestVM* vm)
{
  // Pull the attributes and class off the stack
  Value attributes = vm->fiber->stackTop[-2];
  Value classValue = vm->fiber->stackTop[-1];

  // Remove the stack items
  vm->fiber->stackTop -= 2;

  ObjClass* classObj = classValue.as<ObjClass>();
  classObj->attributes = attributes;
}

// Creates a new class.
//
// If [numFields] is -1, the class is a foreign class. The name and superclass
// should be on top of the fiber's stack. After calling this, the top of the
// stack will contain the new class.
//
// Aborts the current fiber if an error occurs.
NOINLINE
static void createClass(GoldcrestVM* vm, int numFields, ObjModule* module)
{
  // Pull the name and superclass off the stack.
  Value name = vm->fiber->stackTop[-2];
  Value superclass = vm->fiber->stackTop[-1];

  // We have two values on the stack and we are going to leave one, so discard
  // the other slot.
  vm->fiber->stackTop--;

  if (!validateSuperclass(vm, name, superclass, numFields)) return;

  ObjClass* classObj = ObjClass::create(vm, superclass.as<ObjClass>(), numFields,
                                        name.as<ObjString>());
  vm->fiber->stackTop[-1] = Value(classObj);

  if (numFields == -1) bindForeignClass(vm, classObj, module);
}

NOINLINE
static void createForeign(GoldcrestVM* vm, ObjFiber* fiber, Value* stack)
{
  ObjClass* classObj = stack[0].as<ObjClass>();
  ASSERT(classObj->numFields == -1, "Class must be a foreign class.");

  if (classObj->foreign.allocate == nullptr)
  {
    fail(vm, "Could not find the allocator of foreign class '{}'.",
         classObj->name);
    return;
  }

  // Pass the constructor arguments to the allocator as well.
  ASSERT(vm->apiStack == nullptr, "Cannot already be in foreign call.");
  vm->apiStack = stack;
  const int stackSize = fiber->stackSize();

  classObj->foreign.allocate(vm->host);

  // The constructor is called next, with the arguments that are there: discard
  // the slots the allocator has added.
  fiber->stackTop = fiber->stack.get() + stackSize;
  vm->apiStack = nullptr;
}

// Let the host resolve an imported module name if it wants to.
static Value resolveModule(GoldcrestVM* vm, Value name)
{
  // If the host doesn't care to resolve, leave the name alone.
  if (!vm->options.resolve) return name;

  const ObjString* importer = vm->fiber->topFrame().closure->fn->module->name;
  const std::optional<std::string> resolved =
      vm->options.resolve(importer->text(), name.as<ObjString>()->text());
  if (!resolved)
  {
    fail(vm, "Could not resolve module '{}' imported from '{}'.", name,
         importer);
    return NULL_VAL;
  }

  // If they resolved to the same string, we don't need a new one.
  if (*resolved == name.as<ObjString>()->text()) return name;
  return Value(ObjString::create(vm, *resolved));
}

NOINLINE
static Value importModule(GoldcrestVM* vm, Value name)
{
  name = resolveModule(vm, name);

  // If the module is already loaded, we don't need to do anything.
  Value existing = vm->modules->get(name);
  if (!existing.isUndefined()) return existing;

  Root nameRoot(vm, name);

  const std::string_view text = name.as<ObjString>()->text();

  // Let the host try to provide the module.
  std::optional<std::string> loaded;
  if (vm->options.load) loaded = vm->options.load(text);
  const char* source = loaded ? loaded->c_str() : nullptr;

  // If the host didn't provide it, see if it's a built in optional module.
#if GOLDCREST_OPT_META
  if (source == nullptr && text == "meta") source = goldcrestMetaSource();
#endif
#if GOLDCREST_OPT_RANDOM
  if (source == nullptr && text == "random") source = goldcrestRandomSource();
#endif

  if (source == nullptr)
  {
    fail(vm, "Could not load module '{}'.", name);
    return NULL_VAL;
  }

  ObjClosure* moduleClosure = vm->compileSource(name, source, false, true);
  if (moduleClosure == nullptr)
  {
    fail(vm, "Could not compile module '{}'.", name);
    return NULL_VAL;
  }

  // Return the closure that executes the module.
  return Value(moduleClosure);
}

NOINLINE
static Value getModuleVariable(GoldcrestVM* vm, ObjModule* module,
                               Value variableName)
{
  const std::string_view name = variableName.as<ObjString>()->text();
  int symbol = module->variableNames.find(name);
  if (symbol != -1) return module->variables[symbol];

  // It's a runtime error if the imported variable does not exist.
  fail(vm, "Could not find a variable named '{}' in module '{}'.{}",
       variableName, module->name,
       goldcrestVariableHint(vm, module, name).text());
  return NULL_VAL;
}

static bool checkArity(GoldcrestVM* vm, Value value, int numArgs)
{
  ASSERT(value.is<ObjClosure>(), "Receiver must be a closure.");
  ObjFn* fn = value.as<ObjClosure>()->fn;

  // We only care about missing arguments, not extras. The "- 1" is because
  // numArgs includes the receiver, the function itself, which we don't want to
  // count.
  if (numArgs - 1 >= fn->arity) return true;

  return fail(vm, "Function expects more arguments.");
}

// Asks the host whether the script may go on. Returns `false` with the fiber's
// error set if it may not.
NOINLINE
static bool checkInterrupt(GoldcrestVM* vm)
{
  vm->interruptCountdown = INTERRUPT_INTERVAL;
  if (!vm->options.interrupt) return true;

  const std::optional<std::string> message =
      vm->options.interrupt(vm->host.running());
  if (!message) return true;

  vm->fiber->error = Value(ObjString::create(vm, *message));
  return false;
}

NOINLINE
static bool stackOverflow(GoldcrestVM* vm) { return fail(vm, "Stack overflow."); }

// Checks that [fiber] may call one more function. Returns `false` with its
// error set if it recurses too deeply or the host interrupts it.
static inline bool checkCall(GoldcrestVM* vm, ObjFiber* fiber)
{
  if (fiber->numFrames >= MAX_CALL_FRAMES)
  {
    return stackOverflow(vm);
  }

  return --vm->interruptCountdown > 0 || checkInterrupt(vm);
}

// The main bytecode interpreter loop. This is where the magic happens. It is
// also, as you can imagine, highly performance critical.
static goldcrest::Result runInterpreter(GoldcrestVM* vm, ObjFiber* fiber)
{
  // Remember the current fiber so we can find it if a GC happens.
  vm->fiber = fiber;
  fiber->state = FiberState::Root;

  // Hoist these into local variables. They are accessed frequently in the loop
  // but assigned less frequently. Keeping them in locals and updating them when
  // a call frame has been pushed or popped gives a large speed boost.
  CallFrame* frame;
  Value* stackStart;
  Value* stackTop;
  uint8_t* ip;
  ObjFn* fn;

  // These macros are designed to only be invoked within this function.
  #define PUSH(value)  (*stackTop++ = value)
  #define POP()        (*(--stackTop))
  #define DROP()       (stackTop--)
  #define PEEK()       (*(stackTop - 1))
  #define PEEK2()      (*(stackTop - 2))
  #define READ_BYTE()  (*ip++)
  #define READ_SHORT() (ip += 2, static_cast<uint16_t>((ip[-2] << 8) | ip[-1]))

  // Use this to store the local variables back into the fiber and its current
  // CallFrame: before another one is pushed, and before anything that may
  // allocate memory, for the garbage collector to find what is on the stack, or
  // fail, for the stack trace.
  #define STORE_FRAME()                                                        \
      do                                                                       \
      {                                                                        \
        frame->ip = ip;                                                        \
        fiber->stackTop = stackTop;                                            \
      } while (false)

  // Use this after something that may have moved the stack, or the top of it.
  #define LOAD_STACK()                                                         \
      do                                                                       \
      {                                                                        \
        stackStart = frame->stackStart;                                        \
        stackTop = fiber->stackTop;                                            \
      } while (false)

  // Use this after a CallFrame has been pushed or popped to refresh the local
  // variables.
  #define LOAD_FRAME()                                                         \
      do                                                                       \
      {                                                                        \
        frame = &fiber->topFrame();                                            \
        LOAD_STACK();                                                          \
        ip = frame->ip;                                                        \
        fn = frame->closure->fn;                                               \
      } while (false)

  // Terminates the current fiber, which has its error set and its frame stored.
  // If another calling fiber is willing to catch the error, transfers control to
  // it, otherwise exits the interpreter.
  #define RUNTIME_ERROR()                                                      \
      do                                                                       \
      {                                                                        \
        runtimeError(vm);                                                      \
        if (vm->fiber == nullptr)                                              \
        {                                                                      \
          return std::unexpected(goldcrest::Failure::Runtime);                 \
        }                                                                      \
        fiber = vm->fiber;                                                     \
        LOAD_FRAME();                                                          \
        DISPATCH();                                                            \
      } while (false)

  #if GOLDCREST_DEBUG_TRACE_INSTRUCTIONS
    // Prints the stack and instruction before each instruction is executed.
    #define DEBUG_TRACE_INSTRUCTIONS()                                         \
        do                                                                     \
        {                                                                      \
          STORE_FRAME();                                                       \
          goldcrestDumpStack(fiber);                                           \
          goldcrestDumpInstruction(vm, fn, (int)(ip - fn->code.data));         \
        } while (false)
  #else
    #define DEBUG_TRACE_INSTRUCTIONS() do { } while (false)
  #endif

  #if GOLDCREST_COMPUTED_GOTO

  static void* dispatchTable[] = {
    #define OPCODE(name, _) &&code_##name,
    #include "goldcrest_opcodes.h"
    #undef OPCODE
  };

  #define INTERPRET_LOOP    DISPATCH();
  #define CASE_CODE(name)   code_##name

  #define DISPATCH()                                                           \
      do                                                                       \
      {                                                                        \
        DEBUG_TRACE_INSTRUCTIONS();                                            \
        goto *dispatchTable[                                                   \
            instruction = static_cast<Code>(READ_BYTE())];                     \
      } while (false)

  #else

  #define INTERPRET_LOOP                                                       \
      loop:                                                                    \
        DEBUG_TRACE_INSTRUCTIONS();                                            \
        switch (instruction = static_cast<Code>(READ_BYTE()))

  #define CASE_CODE(name)  case CODE_##name
  #define DISPATCH()       goto loop

  #endif

  LOAD_FRAME();

  Code instruction;
  INTERPRET_LOOP
  {
    CASE_CODE(LOAD_LOCAL_0):
    CASE_CODE(LOAD_LOCAL_1):
    CASE_CODE(LOAD_LOCAL_2):
    CASE_CODE(LOAD_LOCAL_3):
    CASE_CODE(LOAD_LOCAL_4):
    CASE_CODE(LOAD_LOCAL_5):
    CASE_CODE(LOAD_LOCAL_6):
    CASE_CODE(LOAD_LOCAL_7):
    CASE_CODE(LOAD_LOCAL_8):
      PUSH(stackStart[instruction - CODE_LOAD_LOCAL_0]);
      DISPATCH();

    CASE_CODE(LOAD_LOCAL):
      PUSH(stackStart[READ_BYTE()]);
      DISPATCH();

    CASE_CODE(COPY):
    {
      Value value = stackTop[-1 - READ_BYTE()];
      PUSH(value);
      DISPATCH();
    }

    CASE_CODE(LOAD_FIELD_THIS):
    {
      uint8_t field = READ_BYTE();
      Value receiver = stackStart[0];
      ASSERT(receiver.is<ObjInstance>(), "Receiver should be instance.");
      ObjInstance* instance = receiver.as<ObjInstance>();
      ASSERT(field < instance->classObj->numFields, "Out of bounds field.");
      PUSH(instance->fields[field]);
      DISPATCH();
    }

    CASE_CODE(POP):   DROP(); DISPATCH();
    CASE_CODE(NULL):  PUSH(NULL_VAL); DISPATCH();
    CASE_CODE(FALSE): PUSH(FALSE_VAL); DISPATCH();
    CASE_CODE(TRUE):  PUSH(TRUE_VAL); DISPATCH();

    CASE_CODE(STORE_LOCAL):
      stackStart[READ_BYTE()] = PEEK();
      DISPATCH();

    CASE_CODE(CONSTANT):
      PUSH(fn->constants[READ_SHORT()]);
      DISPATCH();

    {
      // The opcodes for doing method and superclass calls share a lot of code.
      // However, doing an if() test in the middle of the instruction sequence
      // to handle the bit that is special to super calls makes the non-super
      // call path noticeably slower.
      //
      // Instead, we do this old school using an explicit goto to share code for
      // everything at the tail end of the call-handling code that is the same
      // between normal and superclass calls.
      int numArgs;
      int symbol;

      Value* args;
      ObjClass* classObj;

      Method* method;

    CASE_CODE(CALL_0):
    CASE_CODE(CALL_1):
    CASE_CODE(CALL_2):
    CASE_CODE(CALL_3):
    CASE_CODE(CALL_4):
    CASE_CODE(CALL_5):
    CASE_CODE(CALL_6):
    CASE_CODE(CALL_7):
    CASE_CODE(CALL_8):
    CASE_CODE(CALL_9):
    CASE_CODE(CALL_10):
    CASE_CODE(CALL_11):
    CASE_CODE(CALL_12):
    CASE_CODE(CALL_13):
    CASE_CODE(CALL_14):
    CASE_CODE(CALL_15):
    CASE_CODE(CALL_16):
      // Add one for the implicit receiver argument.
      numArgs = instruction - CODE_CALL_0 + 1;
      symbol = READ_SHORT();

      // The receiver is the first argument.
      args = stackTop - numArgs;
      classObj = vm->classOf(args[0]);
      goto completeCall;

    callOne:
      numArgs = 2;
      symbol = READ_SHORT();
      args = stackTop - numArgs;
      classObj = vm->classOf(args[0]);
      goto completeCall;

    CASE_CODE(SUPER_0):
    CASE_CODE(SUPER_1):
    CASE_CODE(SUPER_2):
    CASE_CODE(SUPER_3):
    CASE_CODE(SUPER_4):
    CASE_CODE(SUPER_5):
    CASE_CODE(SUPER_6):
    CASE_CODE(SUPER_7):
    CASE_CODE(SUPER_8):
    CASE_CODE(SUPER_9):
    CASE_CODE(SUPER_10):
    CASE_CODE(SUPER_11):
    CASE_CODE(SUPER_12):
    CASE_CODE(SUPER_13):
    CASE_CODE(SUPER_14):
    CASE_CODE(SUPER_15):
    CASE_CODE(SUPER_16):
      // Add one for the implicit receiver argument.
      numArgs = instruction - CODE_SUPER_0 + 1;
      symbol = READ_SHORT();

      // The receiver is the first argument.
      args = stackTop - numArgs;

      // The superclass is stored in a constant.
      classObj = fn->constants[READ_SHORT()].as<ObjClass>();
      goto completeCall;

    completeCall:
      // If the class's method table doesn't include the symbol, bail.
      if (symbol >= classObj->methods.count ||
          (method = &classObj->methods[symbol])->type == MethodType::None)
      {
        STORE_FRAME();
        methodNotFound(vm, classObj, args[0], symbol);
        RUNTIME_ERROR();
      }

      switch (method->type)
      {
        case MethodType::Primitive:
          fiber->stackTop = stackTop;
          if (method->as.primitive(vm, args))
          {
            // The result is now in the first arg slot. Discard the other
            // stack slots.
            stackTop = args + 1;
          } else {
            // An error, fiber switch, or call frame change occurred. The
            // primitive has left the stack as it should be.
            frame->ip = ip;

            // If we don't have a fiber to switch to, stop interpreting.
            fiber = vm->fiber;
            if (fiber == nullptr) return {};
            if (fiber->hasError()) RUNTIME_ERROR();
            LOAD_FRAME();
          }
          break;

        case MethodType::FunctionCall:
          STORE_FRAME();
          if (!checkArity(vm, args[0], numArgs) || !checkCall(vm, fiber)) {
            RUNTIME_ERROR();
            break;
          }

          method->as.primitive(vm, args);
          LOAD_FRAME();
          break;

        case MethodType::Foreign:
          STORE_FRAME();
          callForeign(vm, fiber, method->as.foreign, numArgs);
          if (fiber->hasError()) RUNTIME_ERROR();

          // The stack has moved if the method needed more slots than it had.
          LOAD_STACK();
          break;

        case MethodType::Block:
          STORE_FRAME();
          if (!checkCall(vm, fiber)) RUNTIME_ERROR();
          fiber->call(method->as.closure, numArgs);
          LOAD_FRAME();
          break;

        case MethodType::None:
          UNREACHABLE();
          break;
      }
      DISPATCH();
    }

    // The methods with an instruction of their own: see DIRECT_METHODS. Each
    // leaves what it is not for to the method itself.
    #define NUMBER_INFIX(name, expression)                                     \
        CASE_CODE(name):                                                       \
        {                                                                      \
          if (!PEEK2().isNum() || !PEEK().isNum()) goto callOne;               \
          const double b = POP().asNum();                                      \
          const double a = PEEK().asNum();                                     \
          PEEK() = Value(expression);                                          \
          ip += 2;                                                             \
          DISPATCH();                                                          \
        }

    NUMBER_INFIX(ADD, a + b)
    NUMBER_INFIX(SUBTRACT, a - b)
    NUMBER_INFIX(MULTIPLY, a * b)
    NUMBER_INFIX(DIVIDE, a / b)
    NUMBER_INFIX(LESS, a < b)
    NUMBER_INFIX(GREATER, a > b)
    NUMBER_INFIX(LESS_EQUAL, a <= b)
    NUMBER_INFIX(GREATER_EQUAL, a >= b)

    #undef NUMBER_INFIX

    CASE_CODE(EQUAL):
    CASE_CODE(NOT_EQUAL):
    {
      const Value a = PEEK2();
      const Value b = PEEK();

      bool isEqual;
      if (a.isNum() && b.isNum()) isEqual = a.asNum() == b.asNum();
      else if (a.isNull() || a.isBool()) isEqual = a.isSame(b);
      else if (a.is<ObjString>()) isEqual = a.equals(b);
      else goto callOne;

      DROP();
      PEEK() = Value(isEqual == (instruction == CODE_EQUAL));
      ip += 2;
      DISPATCH();
    }

    CASE_CODE(ITERATE):
    {
      const Value sequence = PEEK2();
      const Value iterator = PEEK();

      Value next;
      if (sequence.is<ObjRange>())
      {
        const ObjRange* range = sequence.as<ObjRange>();
        if (iterator.isNum()) next = range->iterate(iterator.asNum());
        else if (iterator.isNull()) next = range->iterate();
        else goto callOne;
      }
      else if (sequence.is<ObjList>())
      {
        const int count = sequence.as<ObjList>()->elements.count;
        if (iterator.isNull()) next = count > 0 ? Value(0.0) : FALSE_VAL;
        else if (const int index = ObjList::indexFrom(iterator, count); index != -1)
        {
          next = index + 1 < count ? Value(index + 1.0) : FALSE_VAL;
        }
        else goto callOne;
      }
      else goto callOne;

      DROP();
      PEEK() = next;
      ip += 2;
      DISPATCH();
    }

    CASE_CODE(ITERATOR_VALUE):
      if (PEEK2().is<ObjRange>())
      {
        // The iterator is the value.
        const Value value = POP();
        PEEK() = value;
        ip += 2;
        DISPATCH();
      }
      goto listElement;

    CASE_CODE(SUBSCRIPT):
      if (PEEK2().is<ObjMap>() && ObjMap::isValidKey(PEEK()))
      {
        const Value value = PEEK2().as<ObjMap>()->get(PEEK());
        DROP();
        PEEK() = value.isUndefined() ? NULL_VAL : value;
        ip += 2;
        DISPATCH();
      }
    listElement:
    {
      if (!PEEK2().is<ObjList>()) goto callOne;

      const ObjList* list = PEEK2().as<ObjList>();
      const int index = ObjList::indexFrom(PEEK(), list->elements.count);
      if (index == -1) goto callOne;

      DROP();
      PEEK() = list->elements[index];
      ip += 2;
      DISPATCH();
    }

    CASE_CODE(LOAD_UPVALUE):
    {
      ObjUpvalue** upvalues = frame->closure->upvalues;
      PUSH(*upvalues[READ_BYTE()]->value);
      DISPATCH();
    }

    CASE_CODE(STORE_UPVALUE):
    {
      ObjUpvalue** upvalues = frame->closure->upvalues;
      *upvalues[READ_BYTE()]->value = PEEK();
      DISPATCH();
    }

    CASE_CODE(LOAD_MODULE_VAR):
      PUSH(fn->module->variables[READ_SHORT()]);
      DISPATCH();

    CASE_CODE(STORE_MODULE_VAR):
      fn->module->variables[READ_SHORT()] = PEEK();
      DISPATCH();

    CASE_CODE(STORE_FIELD_THIS):
    {
      uint8_t field = READ_BYTE();
      Value receiver = stackStart[0];
      ASSERT(receiver.is<ObjInstance>(), "Receiver should be instance.");
      ObjInstance* instance = receiver.as<ObjInstance>();
      ASSERT(field < instance->classObj->numFields, "Out of bounds field.");
      instance->fields[field] = PEEK();
      DISPATCH();
    }

    CASE_CODE(LOAD_FIELD):
    {
      uint8_t field = READ_BYTE();
      Value receiver = POP();
      ASSERT(receiver.is<ObjInstance>(), "Receiver should be instance.");
      ObjInstance* instance = receiver.as<ObjInstance>();
      ASSERT(field < instance->classObj->numFields, "Out of bounds field.");
      PUSH(instance->fields[field]);
      DISPATCH();
    }

    CASE_CODE(STORE_FIELD):
    {
      uint8_t field = READ_BYTE();
      Value receiver = POP();
      ASSERT(receiver.is<ObjInstance>(), "Receiver should be instance.");
      ObjInstance* instance = receiver.as<ObjInstance>();
      ASSERT(field < instance->classObj->numFields, "Out of bounds field.");
      instance->fields[field] = PEEK();
      DISPATCH();
    }

    CASE_CODE(JUMP):
    {
      uint16_t offset = READ_SHORT();
      ip += offset;
      DISPATCH();
    }

    CASE_CODE(LOOP):
    {
      // Jump back to the top of the loop.
      uint16_t offset = READ_SHORT();
      if (--vm->interruptCountdown <= 0)
      {
        STORE_FRAME();
        if (!checkInterrupt(vm)) RUNTIME_ERROR();
      }
      ip -= offset;
      DISPATCH();
    }

    CASE_CODE(JUMP_IF):
    {
      uint16_t offset = READ_SHORT();
      Value condition = POP();

      if (condition.isFalsy()) ip += offset;
      DISPATCH();
    }

    CASE_CODE(AND):
    {
      uint16_t offset = READ_SHORT();
      Value condition = PEEK();

      if (condition.isFalsy())
      {
        // Short-circuit the right hand side.
        ip += offset;
      }
      else
      {
        // Discard the condition and evaluate the right hand side.
        DROP();
      }
      DISPATCH();
    }

    CASE_CODE(OR):
    {
      uint16_t offset = READ_SHORT();
      Value condition = PEEK();

      if (condition.isFalsy())
      {
        // Discard the condition and evaluate the right hand side.
        DROP();
      }
      else
      {
        // Short-circuit the right hand side.
        ip += offset;
      }
      DISPATCH();
    }

    CASE_CODE(CLOSE_UPVALUE):
      // Close the upvalue for the local if we have one.
      closeUpvalues(fiber, stackTop - 1);
      DROP();
      DISPATCH();

    CASE_CODE(RETURN):
    {
      Value result = POP();
      fiber->numFrames--;

      // Close any upvalues still in scope.
      closeUpvalues(fiber, stackStart);

      // If the fiber is complete, end it.
      if (fiber->numFrames == 0)
      {
        // See if there's another fiber to return to. If not, we're done.
        ObjFiber* resumingFiber = fiber->takeCaller();
        if (resumingFiber == nullptr)
        {
          // Store the final result value at the beginning of the stack so the
          // host can get it.
          fiber->stack[0] = result;
          fiber->stackTop = fiber->stack.get() + 1;
          return {};
        }

        fiber = resumingFiber;
        vm->fiber = resumingFiber;

        // Store the result in the resuming fiber.
        fiber->stackTop[-1] = result;
      }
      else
      {
        // Store the result of the block in the first slot, which is where the
        // caller expects it.
        stackStart[0] = result;

        // Discard the stack slots for the call frame (leaving one slot for the
        // result).
        fiber->stackTop = stackStart + 1;
      }

      LOAD_FRAME();
      DISPATCH();
    }

    CASE_CODE(CONSTRUCT):
      ASSERT(stackStart[0].is<ObjClass>(), "'this' should be a class.");
      STORE_FRAME();
      stackStart[0] = Value(ObjInstance::create(
          vm, stackStart[0].as<ObjClass>()));
      DISPATCH();

    CASE_CODE(FOREIGN_CONSTRUCT):
      ASSERT(stackStart[0].is<ObjClass>(), "'this' should be a class.");
      STORE_FRAME();
      createForeign(vm, fiber, stackStart);
      if (fiber->hasError()) RUNTIME_ERROR();

      // The stack has moved if the allocator needed more slots than it had.
      LOAD_STACK();
      DISPATCH();

    CASE_CODE(CLOSURE):
    {
      // Create the closure and push it on the stack before creating upvalues
      // so that it doesn't get collected.
      ObjFn* function = fn->constants[READ_SHORT()].as<ObjFn>();
      STORE_FRAME();
      ObjClosure* closure = ObjClosure::create(vm, function);
      PUSH(Value(closure));
      STORE_FRAME();

      // Capture upvalues, if any.
      for (int i = 0; i < function->numUpvalues; i++)
      {
        uint8_t isLocal = READ_BYTE();
        uint8_t index = READ_BYTE();
        if (isLocal)
        {
          // Make an new upvalue to close over the parent's local variable.
          closure->upvalues[i] = captureUpvalue(vm, fiber,
                                                stackStart + index);
        }
        else
        {
          // Use the same upvalue as the current call frame.
          closure->upvalues[i] = frame->closure->upvalues[index];
        }
      }
      DISPATCH();
    }

    CASE_CODE(END_CLASS):
    {
      STORE_FRAME();
      endClass(vm);
      LOAD_STACK();
      DISPATCH();
    }

    CASE_CODE(CLASS):
    {
      int numFields = READ_BYTE();
      STORE_FRAME();
      createClass(vm, numFields, nullptr);
      if (fiber->hasError()) RUNTIME_ERROR();
      LOAD_STACK();
      DISPATCH();
    }

    CASE_CODE(FOREIGN_CLASS):
    {
      STORE_FRAME();
      createClass(vm, -1, fn->module);
      if (fiber->hasError()) RUNTIME_ERROR();
      LOAD_STACK();
      DISPATCH();
    }

    CASE_CODE(METHOD_INSTANCE):
    CASE_CODE(METHOD_STATIC):
    {
      uint16_t symbol = READ_SHORT();
      ObjClass* classObj = PEEK().as<ObjClass>();
      Value method = PEEK2();
      STORE_FRAME();
      bindMethod(vm, instruction, symbol, fn->module, classObj, method);
      if (fiber->hasError()) RUNTIME_ERROR();
      DROP();
      DROP();
      DISPATCH();
    }

    CASE_CODE(END_MODULE):
    {
      vm->lastModule = fn->module;
      PUSH(NULL_VAL);
      DISPATCH();
    }

    CASE_CODE(IMPORT_MODULE):
    {
      // Make a slot on the stack for the module's fiber to place the return
      // value. It will be popped after this fiber is resumed. Store the
      // imported module's closure in the slot in case a GC happens when
      // invoking the closure.
      Value name = fn->constants[READ_SHORT()];
      STORE_FRAME();
      PUSH(importModule(vm, name));
      if (fiber->hasError()) RUNTIME_ERROR();

      // If we get a closure, call it to execute the module body.
      if (PEEK().is<ObjClosure>())
      {
        STORE_FRAME();
        ObjClosure* closure = PEEK().as<ObjClosure>();
        fiber->call(closure, 1);
        LOAD_FRAME();
      }
      else
      {
        // The module has already been loaded. Remember it so we can import
        // variables from it if needed.
        vm->lastModule = PEEK().as<ObjModule>();
      }

      DISPATCH();
    }

    CASE_CODE(IMPORT_VARIABLE):
    {
      Value variable = fn->constants[READ_SHORT()];
      ASSERT(vm->lastModule != nullptr, "Should have already imported module.");
      STORE_FRAME();
      Value result = getModuleVariable(vm, vm->lastModule, variable);
      if (fiber->hasError()) RUNTIME_ERROR();

      PUSH(result);
      DISPATCH();
    }

    CASE_CODE(END):
      // A CODE_END should always be preceded by a CODE_RETURN. If we get here,
      // the compiler generated wrong code.
      UNREACHABLE();
  }

  // We should only exit this function from an explicit return from CODE_RETURN
  // or a runtime error.
  UNREACHABLE();
  return std::unexpected(goldcrest::Failure::Runtime);

  #undef READ_BYTE
  #undef READ_SHORT
}

goldcrest::Result GoldcrestVM::interpret(Value moduleName, const char* source)
{
  ObjClosure* closure = compileSource(moduleName, source, false, true);
  if (closure == nullptr) return std::unexpected(goldcrest::Failure::Compile);

  ObjFiber* fiber;
  {
    Root closureRoot(this, closure);
    fiber = ObjFiber::create(this, closure);
  }
  apiStack = nullptr;

  return run(fiber);
}

goldcrest::Result GoldcrestVM::run(ObjFiber* fiber) { return runInterpreter(this, fiber); }

GoldcrestHandle* GoldcrestVM::makeHandle(Value value)
{
  GoldcrestHandle* handle;
  {
    Root valueRoot(this, value);
    void* memory = goldcrestReallocate(this, nullptr, 0, sizeof(GoldcrestHandle));
    handle = new (memory) GoldcrestHandle{value, nullptr, handles};
  }

  // Add it to the front of the linked list of handles.
  if (handles != nullptr) handles->prev = handle;
  handles = handle;

  return handle;
}

void GoldcrestVM::releaseHandle(GoldcrestHandle* handle)
{
  ASSERT(handle != nullptr, "Handle cannot be NULL.");

  // Update the VM's head pointer if we're releasing the first handle.
  if (handles == handle) handles = handle->next;

  // Unlink it from the list.
  if (handle->prev != nullptr) handle->prev->next = handle->next;
  if (handle->next != nullptr) handle->next->prev = handle->prev;

  // Clear it out. This isn't strictly necessary since we're going to free it,
  // but it makes for easier debugging.
  handle->prev = nullptr;
  handle->next = nullptr;
  handle->value = NULL_VAL;
  goldcrestReallocate(this, handle, 0, 0);
}

int ObjModule::declare(std::string_view name, int line)
{
  if (variables.count == MAX_MODULE_VARS) return -2;

  // Implicitly defined variables get a "value" that is the line where the
  // variable is first used. We'll use that later to report an error on the
  // right line.
  variables.write(Value(line));
  return variableNames.add(name);
}

int ObjModule::define(std::string_view name, Value value, int* line)
{
  if (variables.count == MAX_MODULE_VARS) return -2;

  // See if the variable is already explicitly or implicitly declared.
  int symbol = variableNames.find(name);

  if (symbol == -1)
  {
    // Brand new variable.
    Root valueRoot(variables.vm, value);
    symbol = variableNames.add(name);
    variables.write(value);
    return symbol;
  }

  // An implicitly declared variable's value will always be a number. Anything
  // else has already been explicitly declared.
  Value& variable = variables[symbol];
  if (!variable.isNum()) return -1;

  // Now we have a real definition.
  if (line != nullptr) *line = static_cast<int>(variable.asNum());
  variable = value;

  // If this was a localname we want to error if it was referenced before this
  // definition.
  return goldcrestIsLocalName(name) ? -3 : symbol;
}

std::optional<goldcrest::Frame> GoldcrestVM::frame(int index) const
{
  ASSERT(fiber != nullptr && index >= 0 && index < fiber->numFrames,
         "No such frame.");

  const CallFrame& call = fiber->frames[fiber->numFrames - 1 - index];
  const ObjFn* fn = call.closure->fn;

  // The stubs that the host calls a method with have no module.
  if (fn->module == nullptr) return std::nullopt;

  // The core module has no name. Which part of it is written in C++ and which in
  // Goldcrest is an implementation detail.
  if (fn->module->name == nullptr) return std::nullopt;

  // -1 because IP has advanced past the instruction that it just executed.
  int instruction = static_cast<int>(call.ip - fn->code.data) - 1;
  if (instruction < 0) instruction = 0;

  return goldcrest::Frame{fn->module->name->text(), fn->debug->name.get(),
                        fn->debug->sourceLines[instruction]};
}
