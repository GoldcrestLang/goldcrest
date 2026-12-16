#include <algorithm>
#include <cstdlib>
#include <new>
#include <string_view>

#include "wren.hpp"
#include "wren_common.h"
#include "wren_compiler.h"
#include "wren_core.h"
#include "wren_debug.h"
#include "wren_hints.h"
#include "wren_primitive.h"
#include "wren_vm.h"

#if WREN_OPT_META
  #include "wren_opt_meta.h"
#endif
#if WREN_OPT_RANDOM
  #include "wren_opt_random.h"
#endif

#if WREN_DEBUG_TRACE_MEMORY || WREN_DEBUG_TRACE_GC
  #include <ctime>
  #include <cstdio>
#endif

// The behavior of realloc() when the size is 0 is implementation defined. It
// may return a non-nullptr pointer which must not be dereferenced but nevertheless
// should be freed. To prevent that, we avoid calling realloc() with a zero
// size.
static void* defaultReallocate(void* ptr, size_t newSize, void* _)
{
  if (newSize == 0)
  {
    free(ptr);
    return nullptr;
  }

  return realloc(ptr, newSize);
}

int wrenGetVersionNumber()
{
  return WREN_VERSION_NUMBER;
}

void wrenInitConfiguration(WrenConfiguration* config)
{
  config->reallocateFn = defaultReallocate;
  config->resolveModuleFn = nullptr;
  config->loadModuleFn = nullptr;
  config->bindForeignMethodFn = nullptr;
  config->bindForeignClassFn = nullptr;
  config->writeFn = nullptr;
  config->errorFn = nullptr;
  config->initialHeapSize = 1024 * 1024 * 10;
  config->minHeapSize = 1024 * 1024;
  config->heapGrowthPercent = 50;
  config->userData = nullptr;
  config->interruptFn = nullptr;
}

WrenVM::WrenVM(const WrenConfiguration& config)
  : config(config), methodNames(this)
{
  // TODO: Should we allocate and free this during a GC?
  // TODO: Tune this.
  grayCapacity = 4;
  gray = static_cast<Obj**>(config.reallocateFn(
      nullptr, grayCapacity * sizeof(Obj*), config.userData));
  nextGC = config.initialHeapSize;

  for (std::string_view method : DIRECT_METHODS)
  {
    wrenSymbolTableAdd(methodNames, method);
  }

  modules = wrenNewMap(this);
  wrenInitializeCore(this);
}

WrenVM::~WrenVM()
{
  // Free all of the GC objects.
  heap.sweep([this](Obj* obj)
  {
    wrenDestroyObj(this, obj);
    return false;
  }, 0);

  // Free up the GC gray set.
  config.reallocateFn(gray, 0, config.userData);

  // Tell the user if they didn't free any handles. We don't want to just free
  // them here because the host app may still have pointers to them that they
  // may try to use. Better to tell them about the bug early.
  ASSERT(handles == nullptr, "All handles have not been released.");
}

WrenVM* wrenNewVM(WrenConfiguration* given)
{
  WrenConfiguration config;
  if (given != nullptr)
  {
    config = *given;
    if (config.reallocateFn == nullptr) config.reallocateFn = defaultReallocate;
  }
  else
  {
    wrenInitConfiguration(&config);
  }

  void* memory = config.reallocateFn(nullptr, sizeof(WrenVM), config.userData);
  return new (memory) WrenVM(config);
}

void wrenFreeVM(WrenVM* vm)
{
  ASSERT(vm->methodNames.count > 0, "VM appears to have already been freed.");

  WrenConfiguration config = vm->config;
  std::destroy_at(vm);
  config.reallocateFn(vm, 0, config.userData);
}

void wrenCollectGarbage(WrenVM* vm)
{
#if WREN_DEBUG_TRACE_MEMORY || WREN_DEBUG_TRACE_GC
  printf("-- gc --\n");

  size_t before = vm->bytesAllocated;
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
  vm->bytesAllocated = 0;

  wrenGrayObj(vm, vm->modules);

  // Temporary roots.
  for (Root* root = vm->roots; root != nullptr; root = root->outer_)
  {
    wrenGrayObj(vm, root->object_);
  }

  // The current fiber.
  wrenGrayObj(vm, vm->fiber);

  // The handles.
  for (WrenHandle* handle = vm->handles;
       handle != nullptr;
       handle = handle->next)
  {
    wrenGrayValue(vm, handle->value);
  }

  // Any object the compiler is using (if there is one).
  if (vm->compiler != nullptr) wrenMarkCompiler(vm, vm->compiler);

  // Method names.
  wrenBlackenSymbolTable(vm, vm->methodNames);

  // Now that we have grayed the roots, do a depth-first search over all of the
  // reachable objects.
  wrenBlackenObjects(vm);

  // Calculate the next gc point, this is the current allocation plus
  // a configured percentage of the current allocation.
  vm->nextGC = vm->bytesAllocated + ((vm->bytesAllocated * vm->config.heapGrowthPercent) / 100);
  if (vm->nextGC < vm->config.minHeapSize) vm->nextGC = vm->config.minHeapSize;

  // Collect the white objects. What there is room for until the next collection
  // can stay allocated.
  vm->heap.sweep([vm](Obj* obj)
  {
    if (!obj->isDark)
    {
      // This object wasn't reached.
      wrenDestroyObj(vm, obj);
      return false;
    }

    // This object was reached, so unmark it (for the next GC).
    obj->isDark = false;
    return true;
  }, vm->nextGC - vm->bytesAllocated);

#if WREN_DEBUG_TRACE_MEMORY || WREN_DEBUG_TRACE_GC
  double elapsed = ((double)clock() / CLOCKS_PER_SEC) - startTime;
  // Explicit cast because size_t has different sizes on 32-bit and 64-bit and
  // we need a consistent type for the format string.
  printf("GC %lu before, %lu after (%lu collected), next at %lu. Took %.3fms.\n",
         (unsigned long)before,
         (unsigned long)vm->bytesAllocated,
         (unsigned long)(before - vm->bytesAllocated),
         (unsigned long)vm->nextGC,
         elapsed*1000.0);
#endif
}

void wrenCountBytes(WrenVM* vm, size_t newBytes)
{
  vm->bytesAllocated += newBytes;

  if (WREN_DEBUG_GC_STRESS || vm->bytesAllocated > vm->nextGC)
  {
    wrenCollectGarbage(vm);
  }
}

void* wrenReallocate(WrenVM* vm, void* memory, size_t oldSize, size_t newSize)
{
#if WREN_DEBUG_TRACE_MEMORY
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
  if (newSize > 0) wrenCountBytes(vm, newSize - oldSize);
  else vm->bytesAllocated -= oldSize;

  return vm->config.reallocateFn(memory, newSize, vm->config.userData);
}

// Captures the local variable [local] into an [Upvalue]. If that local is
// already in an upvalue, the existing one will be used. (This is important to
// ensure that multiple closures closing over the same variable actually see
// the same variable.) Otherwise, it will create a new open upvalue and add it
// the fiber's list of upvalues.
static ObjUpvalue* captureUpvalue(WrenVM* vm, ObjFiber* fiber, Value* local)
{
  // If there are no open upvalues at all, we must need a new one.
  if (fiber->openUpvalues == nullptr)
  {
    fiber->openUpvalues = wrenNewUpvalue(vm, fiber, local);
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
  ObjUpvalue* createdUpvalue = wrenNewUpvalue(vm, fiber, local);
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
// This will try the host's foreign method binder first. If that fails, it
// falls back to handling the built-in modules.
static WrenForeignMethodFn findForeignMethod(WrenVM* vm,
                                             const ObjString* moduleName,
                                             const char* className,
                                             bool isStatic,
                                             const char* signature)
{
  WrenForeignMethodFn method = nullptr;

  if (vm->config.bindForeignMethodFn != nullptr)
  {
    method = vm->config.bindForeignMethodFn(vm, moduleName->value, className,
                                            isStatic, signature);
  }

  // If the host didn't provide it, see if it's an optional one.
  if (method == nullptr)
  {
#if WREN_OPT_META
    if (moduleName->text() == "meta")
    {
      method = wrenMetaBindForeignMethod(vm, className, isStatic, signature);
    }
#endif
#if WREN_OPT_RANDOM
    if (moduleName->text() == "random")
    {
      method = wrenRandomBindForeignMethod(vm, className, isStatic, signature);
    }
#endif
  }

  return method;
}

// Defines [methodValue] as a method on [classObj].
//
// Handles both foreign methods where [methodValue] is a string containing the
// method's signature and Wren methods where [methodValue] is a function.
//
// Aborts the current fiber if the method is a foreign method that could not be
// found.
static void bindMethod(WrenVM* vm, int methodType, int symbol,
                       ObjModule* module, ObjClass* classObj, Value methodValue)
{
  const char* className = classObj->name->value;
  bool isStatic = methodType == CODE_METHOD_STATIC;
  if (isStatic) classObj = classObj->classObj;

  if (methodValue.is<ObjString>())
  {
    WrenForeignMethodFn foreign = findForeignMethod(
        vm, module->name, className, isStatic,
        methodValue.as<ObjString>()->value);
    if (foreign == nullptr)
    {
      vm->fiber->error = wrenStringFormat(vm,
          "Could not find foreign method '{}' for class {} in module '{}'.",
          methodValue, classObj->name, module->name);
      return;
    }

    wrenBindMethod(classObj, symbol, Method(foreign));
  }
  else
  {
    ObjClosure* closure = methodValue.as<ObjClosure>();

    // Patch up the bytecode now that we know the superclass.
    wrenBindMethodCode(classObj, closure->fn);
    wrenBindMethod(classObj, symbol, Method(closure));
  }
}

static void callForeign(WrenVM* vm, ObjFiber* fiber,
                        WrenForeignMethodFn foreign, int numArgs)
{
  ASSERT(vm->apiStack == nullptr, "Cannot already be in foreign call.");
  vm->apiStack = fiber->stackTop - numArgs;

  foreign(vm);

  // Discard the stack slots for the arguments and temporaries but leave one
  // for the result.
  fiber->stackTop = vm->apiStack + 1;

  vm->apiStack = nullptr;
}

// Handles the current fiber having aborted because of an error.
//
// Walks the call chain of fibers, aborting each one until it hits a fiber that
// handles the error. If none do, tells the VM to stop.
static void runtimeError(WrenVM* vm)
{
  ASSERT(vm->fiber->hasError(), "Should only call this after an error.");

  ObjFiber* current = vm->fiber;
  Value error = current->error;

  while (current != nullptr)
  {
    // Every fiber along the call chain gets aborted with the same error.
    current->error = error;

    // If the caller ran this fiber using "try", give it the error and stop.
    if (current->state == FiberState::Try)
    {
      // Make the caller's try method return the error message.
      current->caller->stackTop[-1] = vm->fiber->error;
      vm->fiber = current->caller;
      return;
    }

    // Otherwise, unhook the caller since we will never resume and return to it.
    ObjFiber* caller = current->caller;
    current->caller = nullptr;
    current = caller;
  }

  // If we got here, nothing caught the error, so show the stack trace.
  wrenDebugPrintStackTrace(vm);
  vm->fiber = nullptr;
  vm->apiStack = nullptr;
}

// Aborts the current fiber with an appropriate method not found error for a
// method with [symbol] on [classObj], called on [receiver].
static void methodNotFound(WrenVM* vm, ObjClass* classObj, Value receiver,
                           int symbol)
{
  std::string_view signature = vm->methodNames[symbol]->text();
  vm->fiber->error = wrenStringFormat(vm, "{} does not implement '{}'.{}",
      classObj->name, signature,
      wrenMethodHint(vm, classObj, receiver, signature).text());
}

// Looks up the previously loaded module with [name].
//
// Returns `nullptr` if no module with that name has been loaded.
static ObjModule* getModule(WrenVM* vm, Value name)
{
  Value moduleValue = wrenMapGet(vm->modules, name);
  return !moduleValue.isUndefined() ? moduleValue.as<ObjModule>() : nullptr;
}

static ObjClosure* compileInModule(WrenVM* vm, Value name, const char* source,
                                   bool isExpression, bool printErrors)
{
  // See if the module has already been loaded.
  ObjModule* module = getModule(vm, name);
  if (module == nullptr)
  {
    module = wrenNewModule(vm, name.as<ObjString>());

    // It's possible for the wrenMapSet below to resize the modules map,
    // and trigger a GC while doing so. When this happens it will collect
    // the module we've just created. Once in the map it is safe.
    Root moduleRoot(vm, module);

    // Store it in the VM's module registry so we don't load the same module
    // multiple times.
    wrenMapSet(vm, vm->modules, name, Value(module));

    // Implicitly import the core module.
    ObjModule* coreModule = getModule(vm, NULL_VAL);
    for (int i = 0; i < coreModule->variables.count; i++)
    {
      wrenDefineVariable(vm, module, coreModule->variableNames[i]->text(),
                         coreModule->variables[i]);
    }
  }

  ObjFn* fn = wrenCompile(vm, module, source, isExpression, printErrors);
  if (fn == nullptr)
  {
    // TODO: Should we still store the module even if it didn't compile?
    return nullptr;
  }

  // Functions are always wrapped in closures.
  Root fnRoot(vm, fn);
  return wrenNewClosure(vm, fn);
}

// Verifies that [superclassValue] is a valid object to inherit from. That
// means it must be a class and cannot be the class of any built-in type.
//
// Also validates that it doesn't result in a class with too many fields and
// the other limitations foreign classes have.
//
// If successful, returns `null`. Otherwise, returns a string for the runtime
// error message.
static Value validateSuperclass(WrenVM* vm, Value name, Value superclassValue,
                                int numFields)
{
  // Make sure the superclass is a class.
  if (!superclassValue.is<ObjClass>())
  {
    return wrenStringFormat(vm,
        "Class '{}' cannot inherit from a non-class object.",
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
    return wrenStringFormat(vm,
        "Class '{}' cannot inherit from built-in class '{}'.",
        name, superclass->name);
  }

  if (superclass->numFields == -1)
  {
    return wrenStringFormat(vm,
        "Class '{}' cannot inherit from foreign class '{}'.",
        name, superclass->name);
  }

  if (numFields == -1 && superclass->numFields > 0)
  {
    return wrenStringFormat(vm,
        "Foreign class '{}' may not inherit from a class with fields.",
        name);
  }

  if (superclass->numFields + numFields > MAX_FIELDS)
  {
    return wrenStringFormat(vm,
        "Class '{}' may not have more than 255 fields, including inherited "
        "ones.", name);
  }

  return NULL_VAL;
}

static void bindForeignClass(WrenVM* vm, ObjClass* classObj, ObjModule* module)
{
  WrenForeignClassMethods& methods = classObj->foreign;

  // Check the optional built-in module first so the host can override it.

  if (vm->config.bindForeignClassFn != nullptr)
  {
    methods = vm->config.bindForeignClassFn(vm, module->name->value,
                                            classObj->name->value);
  }

  // If the host didn't provide it, see if it's a built in optional module.
  if (methods.allocate == nullptr && methods.finalize == nullptr)
  {
#if WREN_OPT_RANDOM
    if (module->name->text() == "random")
    {
      methods = wrenRandomBindForeignClass(vm, module->name->value,
                                           classObj->name->value);
    }
#endif
  }
}

// Completes the process for creating a new class.
//
// The class attributes instance and the class itself should be on the
// top of the fiber's stack.
//
// This process handles moving the attribute data for a class from
// compile time to runtime, since it now has all the attributes associated
// with a class, including for methods.
static void endClass(WrenVM* vm)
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
static void createClass(WrenVM* vm, int numFields, ObjModule* module)
{
  // Pull the name and superclass off the stack.
  Value name = vm->fiber->stackTop[-2];
  Value superclass = vm->fiber->stackTop[-1];

  // We have two values on the stack and we are going to leave one, so discard
  // the other slot.
  vm->fiber->stackTop--;

  vm->fiber->error = validateSuperclass(vm, name, superclass, numFields);
  if (vm->fiber->hasError()) return;

  ObjClass* classObj = wrenNewClass(vm, superclass.as<ObjClass>(), numFields,
                                    name.as<ObjString>());
  vm->fiber->stackTop[-1] = Value(classObj);

  if (numFields == -1) bindForeignClass(vm, classObj, module);
}

static void createForeign(WrenVM* vm, ObjFiber* fiber, Value* stack)
{
  ObjClass* classObj = stack[0].as<ObjClass>();
  ASSERT(classObj->numFields == -1, "Class must be a foreign class.");

  if (classObj->foreign.allocate == nullptr)
  {
    fiber->error = wrenStringFormat(vm,
        "Could not find the allocator of foreign class '{}'.", classObj->name);
    return;
  }

  // Pass the constructor arguments to the allocator as well.
  ASSERT(vm->apiStack == nullptr, "Cannot already be in foreign call.");
  vm->apiStack = stack;
  const int stackSize = fiber->stackSize();

  classObj->foreign.allocate(vm);

  // The constructor is called next, with the arguments that are there: discard
  // the slots the allocator has added.
  fiber->stackTop = fiber->stack.get() + stackSize;
  vm->apiStack = nullptr;
}

// Let the host resolve an imported module name if it wants to.
static Value resolveModule(WrenVM* vm, Value name)
{
  // If the host doesn't care to resolve, leave the name alone.
  if (vm->config.resolveModuleFn == nullptr) return name;

  ObjFiber* fiber = vm->fiber;
  ObjFn* fn = fiber->topFrame().closure->fn;
  ObjString* importer = fn->module->name;

  const char* resolved = vm->config.resolveModuleFn(vm, importer->value,
                                                    name.as<ObjString>()->value);
  if (resolved == nullptr)
  {
    vm->fiber->error = wrenStringFormat(vm,
        "Could not resolve module '{}' imported from '{}'.",
        name, importer);
    return NULL_VAL;
  }

  // If they resolved to the exact same string, we don't need to copy it.
  if (resolved == name.as<ObjString>()->value) return name;

  // Copy the string into a Wren String object.
  name = wrenNewString(vm, resolved);
  wrenReallocate(vm, const_cast<char*>(resolved), 0, 0);
  return name;
}

static Value importModule(WrenVM* vm, Value name)
{
  name = resolveModule(vm, name);

  // If the module is already loaded, we don't need to do anything.
  Value existing = wrenMapGet(vm->modules, name);
  if (!existing.isUndefined()) return existing;

  Root nameRoot(vm, name);

  WrenLoadModuleResult result = {};

  // Let the host try to provide the module.
  if (vm->config.loadModuleFn != nullptr)
  {
    result = vm->config.loadModuleFn(vm, name.as<ObjString>()->value);
  }

  // If the host didn't provide it, see if it's a built in optional module.
  if (result.source == nullptr)
  {
    result.onComplete = nullptr;
    ObjString* nameString = name.as<ObjString>();
#if WREN_OPT_META
    if (nameString->text() == "meta") result.source = wrenMetaSource();
#endif
#if WREN_OPT_RANDOM
    if (nameString->text() == "random") result.source = wrenRandomSource();
#endif
  }

  if (result.source == nullptr)
  {
    vm->fiber->error = wrenStringFormat(vm, "Could not load module '{}'.", name);
    return NULL_VAL;
  }

  ObjClosure* moduleClosure = compileInModule(vm, name, result.source, false, true);

  // Now that we're done, give the result back in case there's cleanup to do.
  if(result.onComplete) result.onComplete(vm, name.as<ObjString>()->value, result);

  if (moduleClosure == nullptr)
  {
    vm->fiber->error = wrenStringFormat(vm,
                                        "Could not compile module '{}'.", name);
    return NULL_VAL;
  }

  // Return the closure that executes the module.
  return Value(moduleClosure);
}

static Value getModuleVariable(WrenVM* vm, ObjModule* module,
                               Value variableName)
{
  int symbol = wrenSymbolTableFind(module->variableNames,
                                   variableName.as<ObjString>()->text());
  if (symbol != -1) return module->variables[symbol];

  // It's a runtime error if the imported variable does not exist.
  vm->fiber->error = wrenStringFormat(vm,
      "Could not find a variable named '{}' in module '{}'.{}",
      variableName, module->name,
      wrenVariableHint(vm, module, variableName.as<ObjString>()->text()).text());
  return NULL_VAL;
}

static bool checkArity(WrenVM* vm, Value value, int numArgs)
{
  ASSERT(value.is<ObjClosure>(), "Receiver must be a closure.");
  ObjFn* fn = value.as<ObjClosure>()->fn;

  // We only care about missing arguments, not extras. The "- 1" is because
  // numArgs includes the receiver, the function itself, which we don't want to
  // count.
  if (numArgs - 1 >= fn->arity) return true;

  vm->fiber->error = wrenNewString(vm, "Function expects more arguments.");
  return false;
}

// Asks the host whether the script may go on. Returns `false` with the fiber's
// error set if it may not.
static bool checkInterrupt(WrenVM* vm)
{
  vm->interruptCountdown = INTERRUPT_INTERVAL;
  if (vm->config.interruptFn == nullptr) return true;

  const char* message = vm->config.interruptFn(vm);
  if (message == nullptr) return true;

  vm->fiber->error = wrenNewString(vm, message);
  return false;
}

// Checks that [fiber] may call one more function. Returns `false` with its
// error set if it recurses too deeply or the host interrupts it.
static inline bool checkCall(WrenVM* vm, ObjFiber* fiber)
{
  if (fiber->numFrames >= MAX_CALL_FRAMES)
  {
    fiber->error = wrenNewString(vm, "Stack overflow.");
    return false;
  }

  return --vm->interruptCountdown > 0 || checkInterrupt(vm);
}

// The main bytecode interpreter loop. This is where the magic happens. It is
// also, as you can imagine, highly performance critical.
static WrenInterpretResult runInterpreter(WrenVM* vm, ObjFiber* fiber)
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
        if (vm->fiber == nullptr) return WREN_RESULT_RUNTIME_ERROR;            \
        fiber = vm->fiber;                                                     \
        LOAD_FRAME();                                                          \
        DISPATCH();                                                            \
      } while (false)

  #if WREN_DEBUG_TRACE_INSTRUCTIONS
    // Prints the stack and instruction before each instruction is executed.
    #define DEBUG_TRACE_INSTRUCTIONS()                                         \
        do                                                                     \
        {                                                                      \
          STORE_FRAME();                                                       \
          wrenDumpStack(fiber);                                                \
          wrenDumpInstruction(vm, fn, (int)(ip - fn->code.data));              \
        } while (false)
  #else
    #define DEBUG_TRACE_INSTRUCTIONS() do { } while (false)
  #endif

  #if WREN_COMPUTED_GOTO

  static void* dispatchTable[] = {
    #define OPCODE(name, _) &&code_##name,
    #include "wren_opcodes.h"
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
      classObj = wrenGetClassInline(vm, args[0]);
      goto completeCall;

    callOne:
      numArgs = 2;
      symbol = READ_SHORT();
      args = stackTop - numArgs;
      classObj = wrenGetClassInline(vm, args[0]);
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
            if (fiber == nullptr) return WREN_RESULT_SUCCESS;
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
          wrenCallFunction(vm, fiber, method->as.closure, numArgs);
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
      else if (a.is<ObjString>()) isEqual = wrenValuesEqual(a, b);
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
        else if (const int index = wrenListIndex(iterator, count); index != -1)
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
      if (PEEK2().is<ObjMap>() && wrenMapIsValidKey(PEEK()))
      {
        const Value value = wrenMapGet(PEEK2().as<ObjMap>(), PEEK());
        DROP();
        PEEK() = value.isUndefined() ? NULL_VAL : value;
        ip += 2;
        DISPATCH();
      }
    listElement:
    {
      if (!PEEK2().is<ObjList>()) goto callOne;

      const ObjList* list = PEEK2().as<ObjList>();
      const int index = wrenListIndex(PEEK(), list->elements.count);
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

      if (wrenIsFalsyValue(condition)) ip += offset;
      DISPATCH();
    }

    CASE_CODE(AND):
    {
      uint16_t offset = READ_SHORT();
      Value condition = PEEK();

      if (wrenIsFalsyValue(condition))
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

      if (wrenIsFalsyValue(condition))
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
        if (fiber->caller == nullptr)
        {
          // Store the final result value at the beginning of the stack so the
          // C API can get it.
          fiber->stack[0] = result;
          fiber->stackTop = fiber->stack.get() + 1;
          return WREN_RESULT_SUCCESS;
        }

        ObjFiber* resumingFiber = fiber->caller;
        fiber->caller = nullptr;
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
      stackStart[0] = wrenNewInstance(vm, stackStart[0].as<ObjClass>());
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
      ObjClosure* closure = wrenNewClosure(vm, function);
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
        wrenCallFunction(vm, fiber, closure, 1);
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
  return WREN_RESULT_RUNTIME_ERROR;

  #undef READ_BYTE
  #undef READ_SHORT
}

WrenHandle* wrenMakeCallHandle(WrenVM* vm, const char* signature)
{
  ASSERT(signature != nullptr, "Signature cannot be NULL.");

  std::string_view name = signature;
  ASSERT(!name.empty(), "Signature cannot be empty.");

  // Count the number parameters the method expects: those in the parentheses at
  // the end and those of a subscript.
  std::string_view parameters;
  if (name.ends_with(')')) parameters = name.substr(name.rfind('('));
  int numParams = std::ranges::count(parameters, '_');

  if (name.starts_with('['))
  {
    numParams += std::ranges::count(name.substr(0, name.find(']')), '_');
  }

  // Add the signatue to the method table.
  int method = vm->methodSymbol(name);
  ASSERT(method <= MAX_METHODS, "Method limit reached.");

  // Create a little stub function that assumes the arguments are on the stack
  // and calls the method.
  ObjFn* fn = wrenNewFunction(vm, nullptr, numParams + 1);

  // Wrap the function in a closure and then in a handle. Do this here so it
  // doesn't get collected as we fill it in.
  WrenHandle* value = wrenMakeHandle(vm, Value(fn));
  value->value = Value(wrenNewClosure(vm, fn));

  fn->code.write(CODE_CALL_0 + numParams);
  fn->code.write((method >> 8) & 0xff);
  fn->code.write(method & 0xff);
  fn->code.write(CODE_RETURN);
  fn->code.write(CODE_END);
  fn->debug->sourceLines.fill(0, 5);
  wrenFunctionBindName(vm, fn, name);

  return value;
}

WrenInterpretResult wrenCall(WrenVM* vm, WrenHandle* method)
{
  ASSERT(method != nullptr, "Method cannot be NULL.");
  ASSERT(method->value.is<ObjClosure>(), "Method must be a method handle.");
  ASSERT(vm->fiber != nullptr, "Must set up arguments for call first.");
  ASSERT(vm->apiStack != nullptr, "Must set up arguments for call first.");
  ASSERT(vm->fiber->numFrames == 0, "Can not call from a foreign method.");

  ObjClosure* closure = method->value.as<ObjClosure>();

  ASSERT(vm->fiber->stackSize() >= closure->fn->arity,
         "Stack must have enough arguments for method.");

  // Clear the API stack. Now that wrenCall() has control, we no longer need
  // it. We use this being non-null to tell if re-entrant calls to foreign
  // methods are happening, so it's important to clear it out now so that you
  // can call foreign methods from within calls to wrenCall().
  vm->apiStack = nullptr;

  // Discard any extra temporary slots. We take for granted that the stub
  // function has exactly one slot for each argument.
  vm->fiber->stackTop = &vm->fiber->stack[closure->fn->maxSlots];

  wrenCallFunction(vm, vm->fiber, closure, 0);
  WrenInterpretResult result = runInterpreter(vm, vm->fiber);

  // If the call didn't abort, then set up the API stack to point to the
  // beginning of the stack so the host can access the call's return value.
  if (vm->fiber != nullptr) vm->apiStack = vm->fiber->stack.get();

  return result;
}

WrenHandle* wrenMakeHandle(WrenVM* vm, Value value)
{
  WrenHandle* handle;
  {
    Root valueRoot(vm, value);
    void* memory = wrenReallocate(vm, nullptr, 0, sizeof(WrenHandle));
    handle = new (memory) WrenHandle{value, nullptr, vm->handles};
  }

  // Add it to the front of the linked list of handles.
  if (vm->handles != nullptr) vm->handles->prev = handle;
  vm->handles = handle;

  return handle;
}

void wrenReleaseHandle(WrenVM* vm, WrenHandle* handle)
{
  ASSERT(handle != nullptr, "Handle cannot be NULL.");

  // Update the VM's head pointer if we're releasing the first handle.
  if (vm->handles == handle) vm->handles = handle->next;

  // Unlink it from the list.
  if (handle->prev != nullptr) handle->prev->next = handle->next;
  if (handle->next != nullptr) handle->next->prev = handle->prev;

  // Clear it out. This isn't strictly necessary since we're going to free it,
  // but it makes for easier debugging.
  handle->prev = nullptr;
  handle->next = nullptr;
  handle->value = NULL_VAL;
  wrenReallocate(vm, handle, 0, 0);
}

WrenInterpretResult wrenInterpret(WrenVM* vm, const char* module,
                                  const char* source)
{
  ObjClosure* closure = wrenCompileSource(vm, module, source, false, true);
  if (closure == nullptr) return WREN_RESULT_COMPILE_ERROR;

  ObjFiber* fiber;
  {
    Root closureRoot(vm, closure);
    fiber = wrenNewFiber(vm, closure);
  }
  vm->apiStack = nullptr;

  return runInterpreter(vm, fiber);
}

ObjClosure* wrenCompileSource(WrenVM* vm, const char* module, const char* source,
                            bool isExpression, bool printErrors)
{
  Value name = module != nullptr ? wrenNewString(vm, module) : NULL_VAL;
  Root nameRoot(vm, name);

  return compileInModule(vm, name, source, isExpression, printErrors);
}

Value wrenGetModuleVariable(WrenVM* vm, Value moduleName, Value variableName)
{
  ObjModule* module = getModule(vm, moduleName);
  if (module == nullptr)
  {
    vm->fiber->error = wrenStringFormat(vm, "Module '{}' is not loaded.",
                                        moduleName);
    return NULL_VAL;
  }

  return getModuleVariable(vm, module, variableName);
}

Value wrenFindVariable(const ObjModule* module, std::string_view name)
{
  int symbol = wrenSymbolTableFind(module->variableNames, name);
  return module->variables[symbol];
}

int wrenDeclareVariable(WrenVM* vm, ObjModule* module, std::string_view name,
                        int line)
{
  if (module->variables.count == MAX_MODULE_VARS) return -2;

  // Implicitly defined variables get a "value" that is the line where the
  // variable is first used. We'll use that later to report an error on the
  // right line.
  module->variables.write(Value(line));
  return wrenSymbolTableAdd(module->variableNames, name);
}

int wrenDefineVariable(WrenVM* vm, ObjModule* module, std::string_view name,
                       Value value, int* line)
{
  if (module->variables.count == MAX_MODULE_VARS) return -2;

  // See if the variable is already explicitly or implicitly declared.
  int symbol = wrenSymbolTableFind(module->variableNames, name);

  if (symbol == -1)
  {
    // Brand new variable.
    Root valueRoot(vm, value);
    symbol = wrenSymbolTableAdd(module->variableNames, name);
    module->variables.write(value);
    return symbol;
  }

  // An implicitly declared variable's value will always be a number. Anything
  // else has already been explicitly declared.
  Value& variable = module->variables[symbol];
  if (!variable.isNum()) return -1;

  // Now we have a real definition.
  if (line != nullptr) *line = static_cast<int>(variable.asNum());
  variable = value;

  // If this was a localname we want to error if it was referenced before this
  // definition.
  return wrenIsLocalName(name) ? -3 : symbol;
}

int wrenGetSlotCount(WrenVM* vm)
{
  if (vm->apiStack == nullptr) return 0;

  return static_cast<int>(vm->fiber->stackTop - vm->apiStack);
}

void wrenEnsureSlots(WrenVM* vm, int numSlots)
{
  // If we don't have a fiber accessible, create one for the API to use.
  if (vm->apiStack == nullptr)
  {
    vm->fiber = wrenNewFiber(vm, nullptr);
    vm->apiStack = vm->fiber->stack.get();
  }

  int currentSize = static_cast<int>(vm->fiber->stackTop - vm->apiStack);
  if (currentSize >= numSlots) return;

  // Grow the stack if needed.
  int needed = static_cast<int>(vm->apiStack - vm->fiber->stack.get()) + numSlots;
  wrenEnsureStack(vm, vm->fiber, needed);

  // The garbage collector looks at every slot, so the new ones need a value.
  Value* stackTop = vm->apiStack + numSlots;
  while (vm->fiber->stackTop < stackTop) *vm->fiber->stackTop++ = NULL_VAL;
}

// Ensures that [slot] is a valid index into the API's stack of slots.
static void validateApiSlot(WrenVM* vm, int slot)
{
  ASSERT(slot >= 0, "Slot cannot be negative.");
  ASSERT(slot < wrenGetSlotCount(vm), "Not that many slots.");
}

// Gets the type of the object in [slot].
WrenType wrenGetSlotType(WrenVM* vm, int slot)
{
  validateApiSlot(vm, slot);
  if (vm->apiStack[slot].isBool()) return WREN_TYPE_BOOL;
  if (vm->apiStack[slot].isNum()) return WREN_TYPE_NUM;
  if (vm->apiStack[slot].is<ObjForeign>()) return WREN_TYPE_FOREIGN;
  if (vm->apiStack[slot].is<ObjList>()) return WREN_TYPE_LIST;
  if (vm->apiStack[slot].is<ObjMap>()) return WREN_TYPE_MAP;
  if (vm->apiStack[slot].isNull()) return WREN_TYPE_NULL;
  if (vm->apiStack[slot].is<ObjString>()) return WREN_TYPE_STRING;

  return WREN_TYPE_UNKNOWN;
}

bool wrenGetSlotBool(WrenVM* vm, int slot)
{
  validateApiSlot(vm, slot);
  ASSERT(vm->apiStack[slot].isBool(), "Slot must hold a bool.");

  return vm->apiStack[slot].asBool();
}

const char* wrenGetSlotBytes(WrenVM* vm, int slot, int* length)
{
  validateApiSlot(vm, slot);
  ASSERT(vm->apiStack[slot].is<ObjString>(), "Slot must hold a string.");

  ObjString* string = vm->apiStack[slot].as<ObjString>();
  *length = string->length;
  return string->value;
}

double wrenGetSlotDouble(WrenVM* vm, int slot)
{
  validateApiSlot(vm, slot);
  ASSERT(vm->apiStack[slot].isNum(), "Slot must hold a number.");

  return vm->apiStack[slot].asNum();
}

void* wrenGetSlotForeign(WrenVM* vm, int slot)
{
  validateApiSlot(vm, slot);
  ASSERT(vm->apiStack[slot].is<ObjForeign>(),
         "Slot must hold a foreign instance.");

  return vm->apiStack[slot].as<ObjForeign>()->data;
}

const char* wrenGetSlotString(WrenVM* vm, int slot)
{
  validateApiSlot(vm, slot);
  ASSERT(vm->apiStack[slot].is<ObjString>(), "Slot must hold a string.");

  return vm->apiStack[slot].as<ObjString>()->value;
}

WrenHandle* wrenGetSlotHandle(WrenVM* vm, int slot)
{
  validateApiSlot(vm, slot);
  return wrenMakeHandle(vm, vm->apiStack[slot]);
}

// Stores [value] in [slot] in the foreign call stack.
static void setSlot(WrenVM* vm, int slot, Value value)
{
  validateApiSlot(vm, slot);
  vm->apiStack[slot] = value;
}

void wrenSetSlotBool(WrenVM* vm, int slot, bool value)
{
  setSlot(vm, slot, Value(value));
}

void wrenSetSlotBytes(WrenVM* vm, int slot, const char* bytes, size_t length)
{
  ASSERT(bytes != nullptr, "Byte array cannot be NULL.");
  setSlot(vm, slot, wrenNewString(vm, {bytes, length}));
}

void wrenSetSlotDouble(WrenVM* vm, int slot, double value)
{
  setSlot(vm, slot, Value(value));
}

void* wrenSetSlotNewForeign(WrenVM* vm, int slot, int classSlot, size_t size)
{
  validateApiSlot(vm, slot);
  validateApiSlot(vm, classSlot);
  ASSERT(vm->apiStack[classSlot].is<ObjClass>(), "Slot must hold a class.");

  ObjClass* classObj = vm->apiStack[classSlot].as<ObjClass>();
  ASSERT(classObj->numFields == -1, "Class must be a foreign class.");

  ObjForeign* foreign = wrenNewForeign(vm, classObj, size);
  vm->apiStack[slot] = Value(foreign);

  return foreign->data;
}

void wrenSetSlotNewList(WrenVM* vm, int slot)
{
  setSlot(vm, slot, Value(wrenNewList(vm, 0)));
}

void wrenSetSlotNewMap(WrenVM* vm, int slot)
{
  setSlot(vm, slot, Value(wrenNewMap(vm)));
}

void wrenSetSlotNull(WrenVM* vm, int slot)
{
  setSlot(vm, slot, NULL_VAL);
}

void wrenSetSlotString(WrenVM* vm, int slot, const char* text)
{
  ASSERT(text != nullptr, "String cannot be NULL.");

  setSlot(vm, slot, wrenNewString(vm, text));
}

void wrenSetSlotHandle(WrenVM* vm, int slot, WrenHandle* handle)
{
  ASSERT(handle != nullptr, "Handle cannot be NULL.");

  setSlot(vm, slot, handle->value);
}

int wrenGetListCount(WrenVM* vm, int slot)
{
  validateApiSlot(vm, slot);
  ASSERT(vm->apiStack[slot].is<ObjList>(), "Slot must hold a list.");

  return vm->apiStack[slot].as<ObjList>()->elements.count;
}

void wrenGetListElement(WrenVM* vm, int listSlot, int index, int elementSlot)
{
  validateApiSlot(vm, listSlot);
  validateApiSlot(vm, elementSlot);
  ASSERT(vm->apiStack[listSlot].is<ObjList>(), "Slot must hold a list.");

  const ValueBuffer& elements = vm->apiStack[listSlot].as<ObjList>()->elements;

  uint32_t usedIndex = wrenValidateIndex(elements.count, index);
  ASSERT(usedIndex != UINT32_MAX, "Index out of bounds.");

  vm->apiStack[elementSlot] = elements[usedIndex];
}

void wrenSetListElement(WrenVM* vm, int listSlot, int index, int elementSlot)
{
  validateApiSlot(vm, listSlot);
  validateApiSlot(vm, elementSlot);
  ASSERT(vm->apiStack[listSlot].is<ObjList>(), "Slot must hold a list.");

  ObjList* list = vm->apiStack[listSlot].as<ObjList>();

  uint32_t usedIndex = wrenValidateIndex(list->elements.count, index);
  ASSERT(usedIndex != UINT32_MAX, "Index out of bounds.");

  list->elements[usedIndex] = vm->apiStack[elementSlot];
}

void wrenInsertInList(WrenVM* vm, int listSlot, int index, int elementSlot)
{
  validateApiSlot(vm, listSlot);
  validateApiSlot(vm, elementSlot);
  ASSERT(vm->apiStack[listSlot].is<ObjList>(), "Must insert into a list.");

  ObjList* list = vm->apiStack[listSlot].as<ObjList>();

  // Negative indices count from the end.
  // We don't use wrenValidateIndex here because insert allows 1 past the end.
  if (index < 0) index = list->elements.count + 1 + index;

  ASSERT(index <= list->elements.count, "Index out of bounds.");

  wrenListInsert(vm, list, vm->apiStack[elementSlot], index);
}

int wrenGetMapCount(WrenVM* vm, int slot)
{
  validateApiSlot(vm, slot);
  ASSERT(vm->apiStack[slot].is<ObjMap>(), "Slot must hold a map.");

  ObjMap* map = vm->apiStack[slot].as<ObjMap>();
  return map->count;
}

bool wrenGetMapContainsKey(WrenVM* vm, int mapSlot, int keySlot)
{
  validateApiSlot(vm, mapSlot);
  validateApiSlot(vm, keySlot);
  ASSERT(vm->apiStack[mapSlot].is<ObjMap>(), "Slot must hold a map.");

  Value key = vm->apiStack[keySlot];
  ASSERT(wrenMapIsValidKey(key), "Key must be a value type");
  if (!validateKey(vm, key)) return false;

  ObjMap* map = vm->apiStack[mapSlot].as<ObjMap>();
  Value value = wrenMapGet(map, key);

  return !value.isUndefined();
}

void wrenGetMapValue(WrenVM* vm, int mapSlot, int keySlot, int valueSlot)
{
  validateApiSlot(vm, mapSlot);
  validateApiSlot(vm, keySlot);
  validateApiSlot(vm, valueSlot);
  ASSERT(vm->apiStack[mapSlot].is<ObjMap>(), "Slot must hold a map.");

  ObjMap* map = vm->apiStack[mapSlot].as<ObjMap>();
  Value value = wrenMapGet(map, vm->apiStack[keySlot]);
  if (value.isUndefined()) {
    value = NULL_VAL;
  }

  vm->apiStack[valueSlot] = value;
}

void wrenSetMapValue(WrenVM* vm, int mapSlot, int keySlot, int valueSlot)
{
  validateApiSlot(vm, mapSlot);
  validateApiSlot(vm, keySlot);
  validateApiSlot(vm, valueSlot);
  ASSERT(vm->apiStack[mapSlot].is<ObjMap>(), "Must insert into a map.");

  Value key = vm->apiStack[keySlot];
  ASSERT(wrenMapIsValidKey(key), "Key must be a value type");

  if (!validateKey(vm, key)) {
    return;
  }

  Value value = vm->apiStack[valueSlot];
  ObjMap* map = vm->apiStack[mapSlot].as<ObjMap>();

  wrenMapSet(vm, map, key, value);
}

void wrenRemoveMapValue(WrenVM* vm, int mapSlot, int keySlot,
                        int removedValueSlot)
{
  validateApiSlot(vm, mapSlot);
  validateApiSlot(vm, keySlot);
  ASSERT(vm->apiStack[mapSlot].is<ObjMap>(), "Slot must hold a map.");

  Value key = vm->apiStack[keySlot];
  if (!validateKey(vm, key)) {
    return;
  }

  ObjMap* map = vm->apiStack[mapSlot].as<ObjMap>();
  Value removed = wrenMapRemoveKey(map, key);
  setSlot(vm, removedValueSlot, removed);
}

// Looks up the previously loaded module called [name], or nullptr.
static ObjModule* findModule(WrenVM* vm, const char* name)
{
  ASSERT(name != nullptr, "Module cannot be NULL.");
  return getModule(vm, wrenNewString(vm, name));
}

void wrenGetVariable(WrenVM* vm, const char* module, const char* name,
                     int slot)
{
  ASSERT(name != nullptr, "Variable name cannot be NULL.");

  ObjModule* moduleObj = findModule(vm, module);
  ASSERT(moduleObj != nullptr, "Could not find module.");

  int variableSlot = wrenSymbolTableFind(moduleObj->variableNames, name);
  ASSERT(variableSlot != -1, "Could not find variable.");

  setSlot(vm, slot, moduleObj->variables[variableSlot]);
}

bool wrenHasVariable(WrenVM* vm, const char* module, const char* name)
{
  ASSERT(name != nullptr, "Variable name cannot be NULL.");

  ObjModule* moduleObj = findModule(vm, module);
  ASSERT(moduleObj != nullptr, "Could not find module.");

  return wrenSymbolTableFind(moduleObj->variableNames, name) != -1;
}

bool wrenHasModule(WrenVM* vm, const char* module)
{
  return findModule(vm, module) != nullptr;
}

void wrenAbortFiber(WrenVM* vm, int slot)
{
  validateApiSlot(vm, slot);
  vm->fiber->error = vm->apiStack[slot];
}

int wrenGetFrameCount(WrenVM* vm)
{
  return vm->fiber == nullptr ? 0 : vm->fiber->numFrames;
}

bool wrenGetFrame(WrenVM* vm, int index, WrenFrame* frame)
{
  ASSERT(index >= 0 && index < wrenGetFrameCount(vm), "No such frame.");

  const CallFrame& call = vm->fiber->frames[vm->fiber->numFrames - 1 - index];
  const ObjFn* fn = call.closure->fn;

  // The stubs wrenCall() uses have no module.
  if (fn->module == nullptr) return false;

  // The core module has no name. Which part of it is written in C++ and which in
  // Wren is an implementation detail.
  if (fn->module->name == nullptr) return false;

  // -1 because IP has advanced past the instruction that it just executed.
  int instruction = static_cast<int>(call.ip - fn->code.data) - 1;
  if (instruction < 0) instruction = 0;

  frame->module = fn->module->name->value;
  frame->function = fn->debug->name.get();
  frame->line = fn->debug->sourceLines[instruction];
  return true;
}

void* wrenGetUserData(WrenVM* vm)
{
  return vm->config.userData;
}

void wrenSetUserData(WrenVM* vm, void* userData)
{
  vm->config.userData = userData;
}
