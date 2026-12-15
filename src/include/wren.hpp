#ifndef wren_hpp
#define wren_hpp

// Wren for a host in C++: a VM that frees itself, calls into Wren, and C++
// functions a script can call. All of that is in the namespace wren, the second
// half of this file. The first half is what it is built on: the VM's own
// functions, named wren...(), for what the second half does not have. The two can
// be mixed.
//
//   double add(Counter& counter, double n) { return counter.total += n; }
//
//   constexpr wren::Binding kCounter[] = {wren::method<"add", add>()};
//
//   wren::Options options;
//   options.host = &counter;
//   options.write = [](std::string_view text) { std::cout << text; };
//   options.error = [](const wren::Error& error) { ... };
//
//   wren::Vm vm(options);
//   vm.bind("main", "Counter", kCounter);
//   vm.interpret("main", R"(
//     class Counter {
//       foreign static add(n)
//       static reaches(limit) { add(0) >= limit }
//     }
//   )");
//
//   const wren::Handle counter = vm.variable("main", "Counter");
//   const wren::Handle reaches = vm.method("reaches(_)");
//   if (vm.call(counter, reaches, 10)) ... vm.answer<bool>() ...
//
// Foreign classes and maps are for the VM's own functions.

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
#include <optional>
#include <ranges>
#include <span>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vector>

// The VM's own functions -----------------------------------------------------

// The Wren semantic version number components.
#define WREN_VERSION_MAJOR 0
#define WREN_VERSION_MINOR 4
#define WREN_VERSION_PATCH 0

// A human-friendly string representation of the version.
#define WREN_VERSION_STRING "0.4.0"

// A monotonically increasing numeric representation of the version number. Use
// this if you want to do range checks over versions.
#define WREN_VERSION_NUMBER (WREN_VERSION_MAJOR * 1000000 +                    \
                             WREN_VERSION_MINOR * 1000 +                       \
                             WREN_VERSION_PATCH)

#ifndef WREN_API
  #if defined(_MSC_VER) && defined(WREN_API_DLLEXPORT)
    #define WREN_API __declspec( dllexport )
  #else
    #define WREN_API
  #endif
#endif //WREN_API

// A single virtual machine for executing Wren code.
//
// Wren has no global state, so all state stored by a running interpreter lives
// here.
struct WrenVM;

// A handle to a Wren object.
//
// This lets code outside of the VM hold a persistent reference to an object.
// After a handle is acquired, and until it is released, this ensures the
// garbage collector will not reclaim the object it references.
struct WrenHandle;

// A generic allocation function that handles all explicit memory management
// used by Wren. It's used like so:
//
// - To allocate new memory, [memory] is nullptr and [newSize] is the desired
//   size. It should return the allocated memory or nullptr on failure.
//
// - To attempt to grow an existing allocation, [memory] is the memory, and
//   [newSize] is the desired size. It should return [memory] if it was able to
//   grow it in place, or a new pointer if it had to move it.
//
// - To shrink memory, [memory] and [newSize] are the same as above but it will
//   always return [memory].
//
// - To free memory, [memory] will be the memory to free and [newSize] will be
//   zero. It should return nullptr.
using WrenReallocateFn = void*(*)(void* memory, size_t newSize, void* userData);

// A function callable from Wren code, but implemented in C.
using WrenForeignMethodFn = void (*)(WrenVM* vm);

// A finalizer function for freeing resources owned by an instance of a foreign
// class. Unlike most foreign methods, finalizers do not have access to the VM
// and should not interact with it since it's in the middle of a garbage
// collection.
using WrenFinalizerFn = void (*)(void* data);

// Gives the host a chance to canonicalize the imported module name,
// potentially taking into account the (previously resolved) name of the module
// that contains the import. Typically, this is used to implement relative
// imports.
using WrenResolveModuleFn = const char*(*)(WrenVM* vm,
    const char* importer, const char* name);

// Forward declare
struct WrenLoadModuleResult;

// Called after loadModuleFn is called for module [name]. The original returned result
// is handed back to you in this callback, so that you can free memory if appropriate.
using WrenLoadModuleCompleteFn = void (*)(WrenVM* vm, const char* name, struct WrenLoadModuleResult result);

// The result of a loadModuleFn call.
// [source] is the source code for the module, or nullptr if the module is not found.
// [onComplete] an optional callback that will be called once Wren is done with the result.
struct WrenLoadModuleResult
{
  const char* source;
  WrenLoadModuleCompleteFn onComplete;
  void* userData;
};

// Loads and returns the source code for the module [name].
using WrenLoadModuleFn = WrenLoadModuleResult (*)(WrenVM* vm, const char* name);

// Returns a pointer to a foreign method on [className] in [module] with
// [signature].
using WrenBindForeignMethodFn = WrenForeignMethodFn (*)(WrenVM* vm,
    const char* module, const char* className, bool isStatic,
    const char* signature);

// Displays a string of text to the user.
using WrenWriteFn = void (*)(WrenVM* vm, const char* text);

enum WrenErrorType
{
  // A syntax or resolution error detected at compile time.
  WREN_ERROR_COMPILE,

  // The error message for a runtime error.
  WREN_ERROR_RUNTIME,

  // One entry of a runtime error's stack trace.
  WREN_ERROR_STACK_TRACE
};

// Reports an error to the user.
//
// An error detected during compile time is reported by calling this once with
// [type] `WREN_ERROR_COMPILE`, the resolved name of the [module] and [line]
// where the error occurs, and the compiler's error [message].
//
// A runtime error is reported by calling this once with [type]
// `WREN_ERROR_RUNTIME`, no [module] or [line], and the runtime error's
// [message]. After that, a series of [type] `WREN_ERROR_STACK_TRACE` calls are
// made for each line in the stack trace. Each of those has the resolved
// [module] and [line] where the method or function is defined and [message] is
// the name of the method or function. The middle of a very deep stack trace is
// left out.
using WrenErrorFn = void (*)(
    WrenVM* vm, WrenErrorType type, const char* module, int line,
    const char* message);

struct WrenForeignClassMethods
{
  // The callback invoked when the foreign object is created.
  //
  // This must be provided. Inside the body of this, it must call
  // [wrenSetSlotNewForeign()] exactly once.
  WrenForeignMethodFn allocate;

  // The callback invoked when the garbage collector is about to collect a
  // foreign object's memory.
  //
  // This may be `nullptr` if the foreign class does not need to finalize.
  WrenFinalizerFn finalize;
};

// Returns a pair of pointers to the foreign methods used to allocate and
// finalize the data for instances of [className] in resolved [module].
using WrenBindForeignClassFn = WrenForeignClassMethods (*)(
    WrenVM* vm, const char* module, const char* className);

// Asked every so often while a script runs (see [interruptFn] in
// [WrenConfiguration]). Returning `nullptr` lets the script go on. Returning a
// string aborts the running fiber with it as the runtime error; Wren copies the
// string.
//
// This runs in the middle of the interpreter: it must not call back into [vm],
// other than wrenGetUserData().
using WrenInterruptFn = const char*(*)(WrenVM* vm);

struct WrenConfiguration
{
  // The callback Wren will use to allocate, reallocate, and deallocate memory.
  //
  // If `nullptr`, defaults to a built-in function that uses `realloc` and `free`.
  WrenReallocateFn reallocateFn;

  // The callback Wren uses to resolve a module name.
  //
  // Some host applications may wish to support "relative" imports, where the
  // meaning of an import string depends on the module that contains it. To
  // support that without baking any policy into Wren itself, the VM gives the
  // host a chance to resolve an import string.
  //
  // Before an import is loaded, it calls this, passing in the name of the
  // module that contains the import and the import string. The host app can
  // look at both of those and produce a new "canonical" string that uniquely
  // identifies the module. This string is then used as the name of the module
  // going forward. It is what is passed to [loadModuleFn], how duplicate
  // imports of the same module are detected, and how the module is reported in
  // stack traces.
  //
  // If you leave this function nullptr, then the original import string is
  // treated as the resolved string.
  //
  // If an import cannot be resolved by the embedder, it should return nullptr and
  // Wren will report that as a runtime error.
  //
  // Wren will take ownership of the string you return and free it for you, so
  // it should be allocated using the same allocation function you provide
  // above.
  WrenResolveModuleFn resolveModuleFn;

  // The callback Wren uses to load a module.
  //
  // Since Wren does not talk directly to the file system, it relies on the
  // embedder to physically locate and read the source code for a module. The
  // first time an import appears, Wren will call this and pass in the name of
  // the module being imported. The method will return a result, which contains
  // the source code for that module. Memory for the source is owned by the
  // host application, and can be freed using the onComplete callback.
  //
  // This will only be called once for any given module name. Wren caches the
  // result internally so subsequent imports of the same module will use the
  // previous source and not call this.
  //
  // If a module with the given name could not be found by the embedder, it
  // should return nullptr and Wren will report that as a runtime error.
  WrenLoadModuleFn loadModuleFn;

  // The callback Wren uses to find a foreign method and bind it to a class.
  //
  // When a foreign method is declared in a class, this will be called with the
  // foreign method's module, class, and signature when the class body is
  // executed. It should return a pointer to the foreign function that will be
  // bound to that method.
  //
  // If the foreign function could not be found, this should return nullptr and
  // Wren will report it as runtime error.
  WrenBindForeignMethodFn bindForeignMethodFn;

  // The callback Wren uses to find a foreign class and get its foreign methods.
  //
  // When a foreign class is declared, this will be called with the class's
  // module and name when the class body is executed. It should return the
  // foreign functions uses to allocate and (optionally) finalize the bytes
  // stored in the foreign object when an instance is created.
  WrenBindForeignClassFn bindForeignClassFn;

  // The callback Wren uses to display text when `System.print()` or the other
  // related functions are called.
  //
  // If this is `nullptr`, Wren discards any printed text.
  WrenWriteFn writeFn;

  // The callback Wren uses to report errors.
  //
  // When an error occurs, this will be called with the module name, line
  // number, and an error message. If this is `nullptr`, Wren doesn't report any
  // errors.
  WrenErrorFn errorFn;

  // The number of bytes Wren will allocate before triggering the first garbage
  // collection.
  //
  // If zero, defaults to 10MB.
  size_t initialHeapSize;

  // After a collection occurs, the threshold for the next collection is
  // determined based on the number of bytes remaining in use. This allows Wren
  // to shrink its memory usage automatically after reclaiming a large amount
  // of memory.
  //
  // This can be used to ensure that the heap does not get too small, which can
  // in turn lead to a large number of collections afterwards as the heap grows
  // back to a usable size.
  //
  // If zero, defaults to 1MB.
  size_t minHeapSize;

  // Wren will resize the heap automatically as the number of bytes
  // remaining in use after a collection changes. This number determines the
  // amount of additional memory Wren will use after a collection, as a
  // percentage of the current heap size.
  //
  // For example, say that this is 50. After a garbage collection, when there
  // are 400 bytes of memory still in use, the next collection will be triggered
  // after a total of 600 bytes are allocated (including the 400 already in
  // use.)
  //
  // Setting this to a smaller number wastes less memory, but triggers more
  // frequent garbage collections.
  //
  // If zero, defaults to 50.
  int heapGrowthPercent;

  // User-defined data associated with the VM.
  void* userData;

  // The callback Wren uses to ask whether a script may go on running. It is
  // called once for every few thousand loop iterations and calls, so a host can
  // stop a script that never returns: one past a deadline, or one the user
  // wants to break out of.
  //
  // A script can catch the error with `Fiber.try()`. One that then goes on
  // looping is asked about again.
  //
  // If this is `nullptr`, scripts are never interrupted.
  WrenInterruptFn interruptFn;

};

enum WrenInterpretResult
{
  WREN_RESULT_SUCCESS,
  WREN_RESULT_COMPILE_ERROR,
  WREN_RESULT_RUNTIME_ERROR
};

// The type of an object stored in a slot.
//
// This is not necessarily the object's *class*, but instead its low level
// representation type.
enum WrenType
{
  WREN_TYPE_BOOL,
  WREN_TYPE_NUM,
  WREN_TYPE_FOREIGN,
  WREN_TYPE_LIST,
  WREN_TYPE_MAP,
  WREN_TYPE_NULL,
  WREN_TYPE_STRING,

  // The object is of a type that isn't accessible to the host.
  WREN_TYPE_UNKNOWN
};

// A call that is running, as [wrenGetFrame] describes it.
struct WrenFrame
{
  // The resolved name of the module the code is in, and the method or function,
  // as a stack trace names it. Both are the VM's, and good while the call runs.
  const char* module;
  const char* function;

  // The line it is on: for all but the innermost, where it called the next one.
  int line;
};

// Get the current wren version number.
//
// Can be used to range checks over versions.
WREN_API int wrenGetVersionNumber();

// Initializes [configuration] with all of its default values.
//
// Call this before setting the particular fields you care about.
WREN_API void wrenInitConfiguration(WrenConfiguration* configuration);

// Creates a new Wren virtual machine using the given [configuration]. Wren
// will copy the configuration data, so the argument passed to this can be
// freed after calling this. If [configuration] is `nullptr`, uses a default
// configuration.
WREN_API WrenVM* wrenNewVM(WrenConfiguration* configuration);

// Disposes of all resources is use by [vm], which was previously created by a
// call to [wrenNewVM].
WREN_API void wrenFreeVM(WrenVM* vm);

// Immediately run the garbage collector to free unused memory.
WREN_API void wrenCollectGarbage(WrenVM* vm);

// Runs [source], a string of Wren source code in a new fiber in [vm] in the
// context of resolved [module].
WREN_API WrenInterpretResult wrenInterpret(WrenVM* vm, const char* module,
                                  const char* source);

// Creates a handle that can be used to invoke a method with [signature] on
// using a receiver and arguments that are set up on the stack.
//
// This handle can be used repeatedly to directly invoke that method from C
// code using [wrenCall].
//
// When you are done with this handle, it must be released using
// [wrenReleaseHandle].
WREN_API WrenHandle* wrenMakeCallHandle(WrenVM* vm, const char* signature);

// Calls [method], using the receiver and arguments previously set up on the
// stack.
//
// [method] must have been created by a call to [wrenMakeCallHandle]. The
// arguments to the method must be already on the stack. The receiver should be
// in slot 0 with the remaining arguments following it, in order. It is an
// error if the number of arguments provided does not match the method's
// signature.
//
// After this returns, you can access the return value from slot 0 on the stack.
WREN_API WrenInterpretResult wrenCall(WrenVM* vm, WrenHandle* method);

// Releases the reference stored in [handle]. After calling this, [handle] can
// no longer be used.
WREN_API void wrenReleaseHandle(WrenVM* vm, WrenHandle* handle);

// The following functions are intended to be called from foreign methods or
// finalizers. The interface Wren provides to a foreign method is like a
// register machine: you are given a numbered array of slots that values can be
// read from and written to. Values always live in a slot (unless explicitly
// captured using wrenGetSlotHandle(), which ensures the garbage collector can
// find them.
//
// When your foreign function is called, you are given one slot for the receiver
// and each argument to the method. The receiver is in slot 0 and the arguments
// are in increasingly numbered slots after that. You are free to read and
// write to those slots as you want. If you want more slots to use as scratch
// space, you can call wrenEnsureSlots() to add more.
//
// When your function returns, every slot except slot zero is discarded and the
// value in slot zero is used as the return value of the method. If you don't
// store a return value in that slot yourself, it will retain its previous
// value, the receiver.
//
// While Wren is dynamically typed, C is not. This means the C interface has to
// support the various types of primitive values a Wren variable can hold: bool,
// double, string, etc. If we supported this for every operation here,
// there would be a combinatorial explosion of functions, like "get a
// double-valued element from a list", "insert a string key and double value
// into a map", etc.
//
// To avoid that, the only way to convert to and from a raw C value is by going
// into and out of a slot. All other functions work with values already in a
// slot. So, to add an element to a list, you put the list in one slot, and the
// element in another. Then there is a single API function wrenInsertInList()
// that takes the element out of that slot and puts it into the list.
//
// The goal of this API is to be easy to use while not compromising performance.
// The latter means it does not do type or bounds checking at runtime except
// using assertions which are generally removed from release builds. C is an
// unsafe language, so it's up to you to be careful to use it correctly. In
// return, you get a very fast FFI.

// Returns the number of slots available to the current foreign method.
WREN_API int wrenGetSlotCount(WrenVM* vm);

// Ensures that the foreign method stack has at least [numSlots] available for
// use, growing the stack if needed.
//
// Does not shrink the stack if it has more than enough slots.
//
// It is an error to call this from a finalizer.
WREN_API void wrenEnsureSlots(WrenVM* vm, int numSlots);

// Gets the type of the object in [slot].
WREN_API WrenType wrenGetSlotType(WrenVM* vm, int slot);

// Reads a boolean value from [slot].
//
// It is an error to call this if the slot does not contain a boolean value.
WREN_API bool wrenGetSlotBool(WrenVM* vm, int slot);

// Reads a byte array from [slot].
//
// The memory for the returned string is owned by Wren. You can inspect it
// while in your foreign method, but cannot keep a pointer to it after the
// function returns, since the garbage collector may reclaim it.
//
// Returns a pointer to the first byte of the array and fill [length] with the
// number of bytes in the array.
//
// It is an error to call this if the slot does not contain a string.
WREN_API const char* wrenGetSlotBytes(WrenVM* vm, int slot, int* length);

// Reads a number from [slot].
//
// It is an error to call this if the slot does not contain a number.
WREN_API double wrenGetSlotDouble(WrenVM* vm, int slot);

// Reads a foreign object from [slot] and returns a pointer to the foreign data
// stored with it.
//
// It is an error to call this if the slot does not contain an instance of a
// foreign class.
WREN_API void* wrenGetSlotForeign(WrenVM* vm, int slot);

// Reads a string from [slot].
//
// The memory for the returned string is owned by Wren. You can inspect it
// while in your foreign method, but cannot keep a pointer to it after the
// function returns, since the garbage collector may reclaim it.
//
// It is an error to call this if the slot does not contain a string.
WREN_API const char* wrenGetSlotString(WrenVM* vm, int slot);

// Creates a handle for the value stored in [slot].
//
// This will prevent the object that is referred to from being garbage collected
// until the handle is released by calling [wrenReleaseHandle()].
WREN_API WrenHandle* wrenGetSlotHandle(WrenVM* vm, int slot);

// Stores the boolean [value] in [slot].
WREN_API void wrenSetSlotBool(WrenVM* vm, int slot, bool value);

// Stores the array [length] of [bytes] in [slot].
//
// The bytes are copied to a new string within Wren's heap, so you can free
// memory used by them after this is called.
WREN_API void wrenSetSlotBytes(WrenVM* vm, int slot, const char* bytes, size_t length);

// Stores the numeric [value] in [slot].
WREN_API void wrenSetSlotDouble(WrenVM* vm, int slot, double value);

// Creates a new instance of the foreign class stored in [classSlot] with [size]
// bytes of raw storage and places the resulting object in [slot].
//
// This does not invoke the foreign class's constructor on the new instance. If
// you need that to happen, call the constructor from Wren, which will then
// call the allocator foreign method. In there, call this to create the object
// and then the constructor will be invoked when the allocator returns.
//
// Returns a pointer to the foreign object's data.
WREN_API void* wrenSetSlotNewForeign(WrenVM* vm, int slot, int classSlot, size_t size);

// Stores a new empty list in [slot].
WREN_API void wrenSetSlotNewList(WrenVM* vm, int slot);

// Stores a new empty map in [slot].
WREN_API void wrenSetSlotNewMap(WrenVM* vm, int slot);

// Stores null in [slot].
WREN_API void wrenSetSlotNull(WrenVM* vm, int slot);

// Stores the string [text] in [slot].
//
// The [text] is copied to a new string within Wren's heap, so you can free
// memory used by it after this is called. The length is calculated using
// [strlen()]. If the string may contain any null bytes in the middle, then you
// should use [wrenSetSlotBytes()] instead.
WREN_API void wrenSetSlotString(WrenVM* vm, int slot, const char* text);

// Stores the value captured in [handle] in [slot].
//
// This does not release the handle for the value.
WREN_API void wrenSetSlotHandle(WrenVM* vm, int slot, WrenHandle* handle);

// Returns the number of elements in the list stored in [slot].
WREN_API int wrenGetListCount(WrenVM* vm, int slot);

// Reads element [index] from the list in [listSlot] and stores it in
// [elementSlot].
WREN_API void wrenGetListElement(WrenVM* vm, int listSlot, int index, int elementSlot);

// Sets the value stored at [index] in the list at [listSlot],
// to the value from [elementSlot].
WREN_API void wrenSetListElement(WrenVM* vm, int listSlot, int index, int elementSlot);

// Takes the value stored at [elementSlot] and inserts it into the list stored
// at [listSlot] at [index].
//
// As in Wren, negative indexes can be used to insert from the end. To append
// an element, use `-1` for the index.
WREN_API void wrenInsertInList(WrenVM* vm, int listSlot, int index, int elementSlot);

// Returns the number of entries in the map stored in [slot].
WREN_API int wrenGetMapCount(WrenVM* vm, int slot);

// Returns true if the key in [keySlot] is found in the map placed in [mapSlot].
WREN_API bool wrenGetMapContainsKey(WrenVM* vm, int mapSlot, int keySlot);

// Retrieves a value with the key in [keySlot] from the map in [mapSlot] and
// stores it in [valueSlot].
WREN_API void wrenGetMapValue(WrenVM* vm, int mapSlot, int keySlot, int valueSlot);

// Takes the value stored at [valueSlot] and inserts it into the map stored
// at [mapSlot] with key [keySlot].
WREN_API void wrenSetMapValue(WrenVM* vm, int mapSlot, int keySlot, int valueSlot);

// Removes a value from the map in [mapSlot], with the key from [keySlot],
// and place it in [removedValueSlot]. If not found, [removedValueSlot] is
// set to null, the same behaviour as the Wren Map API.
WREN_API void wrenRemoveMapValue(WrenVM* vm, int mapSlot, int keySlot,
                        int removedValueSlot);

// Looks up the top level variable with [name] in resolved [module] and stores
// it in [slot].
WREN_API void wrenGetVariable(WrenVM* vm, const char* module, const char* name,
                     int slot);

// Looks up the top level variable with [name] in resolved [module],
// returns false if not found. The module must be imported at the time,
// use wrenHasModule to ensure that before calling.
WREN_API bool wrenHasVariable(WrenVM* vm, const char* module, const char* name);

// Returns true if [module] has been imported/resolved before, false if not.
WREN_API bool wrenHasModule(WrenVM* vm, const char* module);

// Sets the current fiber to be aborted, and uses the value in [slot] as the
// runtime error object.
WREN_API void wrenAbortFiber(WrenVM* vm, int slot);

// Returns the number of calls running in the current fiber, for a foreign method
// to find out who called it. Zero when nothing runs.
WREN_API int wrenGetFrameCount(WrenVM* vm);

// Describes a running call in [frame]: 0 is the innermost, the one that called
// the foreign method, and the last is the one the fiber began with.
//
// Returns `false`, and leaves [frame] as it is, for a call that a script's author
// has no source of: the core library's, or the one wrenCall() makes.
WREN_API bool wrenGetFrame(WrenVM* vm, int index, WrenFrame* frame);

// Returns the user data associated with the WrenVM.
WREN_API void* wrenGetUserData(WrenVM* vm);

// Sets user data associated with the WrenVM.
WREN_API void wrenSetUserData(WrenVM* vm, void* userData);

// The C++ API -----------------------------------------------------------------

namespace wren
{

// A string with the zero at its end that the VM's functions want.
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
  WrenVM* vm = nullptr;

  void operator()(WrenHandle* handle) const { wrenReleaseHandle(vm, handle); }
};

// A value or a method the VM keeps for the host; given back when this goes. It
// must not outlive its VM: declare it after.
using Handle = std::unique_ptr<WrenHandle, ReleaseHandle>;

// A call that is running: see [Vm::frames].
struct Frame
{
  std::string_view module;

  // The method or function, as a stack trace names it.
  std::string_view function;

  int line;
};

// What a script did wrong. [WrenErrorFn] says which parts the types have, and in
// which order they come.
struct Error
{
  WrenErrorType type;
  std::string_view module;
  int line;
  std::string_view message;
};

using Clock = std::chrono::steady_clock;

// Slots -----------------------------------------------------------------------

// The C++ types a slot is read as or set from. In a foreign method, slot 0 is
// the receiver and then the answer; the arguments start at slot 1.

// The list in a slot, read an element at a time through a slot after the ones in
// use. Good for as long as the slot is.
class List
{
 public:
  List(WrenVM* vm, int slot)
    : vm_(vm), slot_(slot), element_(wrenGetSlotCount(vm)) {}

  int size() const { return wrenGetListCount(vm_, slot_); }

  // Element [index], which must be there, if it is a [T].
  template <typename T>
  std::optional<T> at(int index) const;

 private:
  WrenVM* vm_;
  int slot_;
  int element_;
};

template <typename T>
inline constexpr bool kIsOptional = false;
template <typename T>
inline constexpr bool kIsOptional<std::optional<T>> = true;

// Whether [slot] holds a [T]:
//
// - A number. NaN is none, as it is what a script gets by mistake and what C++
//   rarely expects; nor is a number that an integer type has no room for.
// - A bool, a string as std::string_view, or a List.
// - A Handle: whatever is there.
// - An optional of those, where null is nullopt.
template <typename T>
bool holds(WrenVM* vm, int slot)
{
  if constexpr (kIsOptional<T>)
  {
    return wrenGetSlotType(vm, slot) == WREN_TYPE_NULL ||
           holds<typename T::value_type>(vm, slot);
  }
  else if constexpr (std::same_as<T, bool>)
  {
    return wrenGetSlotType(vm, slot) == WREN_TYPE_BOOL;
  }
  else if constexpr (std::is_arithmetic_v<T>)
  {
    if (wrenGetSlotType(vm, slot) != WREN_TYPE_NUM) return false;
    const double value = wrenGetSlotDouble(vm, slot);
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
    return wrenGetSlotType(vm, slot) == WREN_TYPE_STRING;
  }
  else if constexpr (std::same_as<T, List>)
  {
    return wrenGetSlotType(vm, slot) == WREN_TYPE_LIST;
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

// The [T] in [slot], which holds one. An integer drops the fraction. A string is
// good for as long as Wren keeps it: an argument, until the method returns.
template <typename T>
T get(WrenVM* vm, int slot)
{
  if constexpr (kIsOptional<T>)
  {
    if (wrenGetSlotType(vm, slot) == WREN_TYPE_NULL) return std::nullopt;
    return get<typename T::value_type>(vm, slot);
  }
  else if constexpr (std::same_as<T, bool>)
  {
    return wrenGetSlotBool(vm, slot);
  }
  else if constexpr (std::same_as<T, std::string_view>)
  {
    int length = 0;
    const char* bytes = wrenGetSlotBytes(vm, slot, &length);
    return {bytes, static_cast<std::size_t>(length)};
  }
  else if constexpr (std::same_as<T, List>)
  {
    return List(vm, slot);
  }
  else if constexpr (std::same_as<T, Handle>)
  {
    return Handle(wrenGetSlotHandle(vm, slot), {vm});
  }
  else
  {
    return static_cast<T>(wrenGetSlotDouble(vm, slot));
  }
}

// Sets [slot] to a number, a bool, a string, what a Handle keeps, an optional of
// those, or any range of them as a list. The elements of a list pass through the
// slots after [slot].
template <typename T>
void put(WrenVM* vm, int slot, const T& value)
{
  if constexpr (std::same_as<T, Handle>)
  {
    wrenSetSlotHandle(vm, slot, value.get());
  }
  else if constexpr (kIsOptional<T>)
  {
    if (value) put(vm, slot, *value);
    else wrenSetSlotNull(vm, slot);
  }
  else if constexpr (std::same_as<T, bool>)
  {
    wrenSetSlotBool(vm, slot, value);
  }
  else if constexpr (std::is_arithmetic_v<T>)
  {
    wrenSetSlotDouble(vm, slot, static_cast<double>(value));
  }
  else if constexpr (std::convertible_to<const T&, std::string_view>)
  {
    const std::string_view text = value;
    wrenSetSlotBytes(vm, slot, text.data(), text.size());
  }
  else if constexpr (std::ranges::input_range<const T&>)
  {
    wrenEnsureSlots(vm, slot + 2);
    wrenSetSlotNewList(vm, slot);
    for (const auto& element : value)
    {
      put(vm, slot + 1, element);
      wrenInsertInList(vm, slot, -1, slot + 1);
    }
  }
  else
  {
    static_assert(false, "A slot is not set from this type.");
  }
}

template <typename T>
std::optional<T> List::at(int index) const
{
  wrenEnsureSlots(vm_, element_ + 1);
  wrenGetListElement(vm_, slot_, index, element_);
  if (!holds<T>(vm_, element_)) return std::nullopt;
  return get<T>(vm_, element_);
}

// Ends the running foreign method with a runtime error.
inline void abortFiber(WrenVM* vm, std::string_view message)
{
  wrenSetSlotBytes(vm, 0, message.data(), message.size());
  wrenAbortFiber(vm, 0);
}

// Functions a script can call -------------------------------------------------

// A foreign static method: its signature, as Wren spells it, and what runs it.
struct Binding
{
  const char* signature;
  WrenForeignMethodFn fn;
};

// What a Vm is made with.
struct Options
{
  // The object that bound functions take as their first parameter, if they do.
  // It must be of the very type they name.
  void* host = nullptr;

  // Displays the text of System.print() and the like. It comes in pieces: the
  // end of a line is one of its own.
  std::function<void(std::string_view text)> write;

  std::function<void(const Error& error)> error;

  // The source of the module that a script imports, or nullopt if there is none.
  // "random" and "meta" are Wren's own when this does not know them.
  std::function<std::optional<std::string>(std::string_view name)> load;

  // Asked every so often while a script runs, with how long it has been running
  // for: since interpret() or call(), or the last restartClock(). A message stops
  // the script with it as the runtime error. This must not call into the VM.
  std::function<std::optional<std::string>(Clock::duration running)> interrupt;

  // The rest: memory, how module names are resolved, foreign classes. The Vm sets
  // what the members above stand for, the foreign methods and the user data.
  WrenConfiguration configuration = []
  {
    WrenConfiguration defaults;
    wrenInitConfiguration(&defaults);
    return defaults;
  }();
};

namespace detail
{

// What a Vm's user data is.
struct State
{
  struct Class
  {
    std::string module;
    std::string name;
    std::span<const Binding> methods;
  };

  Options options;
  std::vector<Class> classes = {};
  Clock::time_point began = Clock::now();
  std::string interruption = {};

  static State& of(WrenVM* vm)
  {
    return *static_cast<State*>(wrenGetUserData(vm));
  }
};

}  // namespace detail

// The host of a VM that a Vm owns, for a WrenForeignMethodFn.
template <typename Host>
Host& host(WrenVM* vm)
{
  return *static_cast<Host*>(detail::State::of(vm).options.host);
}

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
void answer(WrenVM* vm, Run run)
{
  using T = std::invoke_result_t<Run>;
  if constexpr (std::is_void_v<T>)
  {
    run();
    wrenSetSlotNull(vm, 0);
  }
  else if constexpr (kIsExpected<T>)
  {
    const T result = run();
    if (!result) return abortFiber(vm, result.error());
    answer(vm, [&]() -> decltype(auto) { return *result; });
  }
  else
  {
    put(vm, 0, run());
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
bool check(WrenVM* vm, const char* name, int index)
{
  if (holds<T>(vm, index)) return true;
  abortFiber(vm, std::string(name) + ": argument " + std::to_string(index) +
                     " must be " + nameOf<T>());
  return false;
}

// The foreign method that runs [kFn]. [Host] is void if that takes none.
template <Name kName, auto kFn, typename Host, typename... Args>
void call(WrenVM* vm)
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
          return kFn(get<Args>(vm, static_cast<int>(I + 1))...);
        }
        else
        {
          return kFn(host<Host>(vm), get<Args>(vm, static_cast<int>(I + 1))...);
        }
      });
    }
    catch (const std::exception& error)
    {
      abortFiber(vm, std::string(kName.text) + ": " + error.what());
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
// arguments, of the types holds() knows. With an argument of another type the
// function is not called and the fiber is aborted.
//
// What it returns goes back to Wren as put() has it, void as null. If it returns
// a std::expected with an error, or throws, that aborts the fiber.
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

// The one of [names] that [name] is most likely a misspelling of, for a message
// about a name that is not known; empty if none is like it. The VM's own errors
// find their suggestions the same way.
std::string_view nearest(std::string_view name,
                         std::span<const std::string_view> names);

// The VM ----------------------------------------------------------------------

class Vm
{
 public:
  explicit Vm(Options options);

  // For the VM's own functions.
  WrenVM* get() const { return vm_.get(); }

  // Makes [methods] the foreign static methods of a class, for when a script
  // declares it. They must outlive the VM.
  void bind(std::string module, std::string className,
            std::span<const Binding> methods);

  // Runs [source] as (more of) a module. `false` if it does not compile or ends
  // with an error, after that was reported.
  bool interpret(CString module, CString source);

  bool hasVariable(CString module, CString name) const;

  // A top-level variable of a module, which must be there. A class is one.
  Handle variable(CString module, CString name);

  // A method for call(), as Wren spells it: "tick(_)", or "idle" for a getter.
  Handle method(CString signature);

  // Calls [method] on [receiver], with an argument for each of its parameters.
  // `false` if that ends with an error, after it was reported. Not for a function
  // that Wren called.
  template <typename... Args>
  bool call(const Handle& receiver, const Handle& method, const Args&... args)
  {
    restartClock();
    wrenEnsureSlots(get(), 1 + static_cast<int>(sizeof...(Args)));
    put(get(), 0, receiver);
    [[maybe_unused]] int slot = 1;
    (put(get(), slot++, args), ...);
    return wrenCall(get(), method.get()) == WREN_RESULT_SUCCESS;
  }

  // What the last call() returned, if it is a [T]. Only after one that worked; a
  // string is good until the next.
  template <typename T>
  std::optional<T> answer() const
  {
    if (!holds<T>(get(), 0)) return std::nullopt;
    return wren::get<T>(get(), 0);
  }

  // The calls running in the current fiber, the innermost first, as Frames: for a
  // bound function to find out who called it. Those of the core library are left
  // out. The view is good until the function returns.
  auto frames() const
  {
    const auto frameAt = [vm = get()](int index) -> std::optional<Frame>
    {
      WrenFrame frame;
      if (!wrenGetFrame(vm, index, &frame)) return std::nullopt;
      return Frame{frame.module, frame.function, frame.line};
    };
    return std::views::iota(0, wrenGetFrameCount(get())) |
           std::views::transform(frameAt) |
           std::views::filter([](const auto& frame) { return frame.has_value(); }) |
           std::views::transform([](const auto& frame) { return *frame; });
  }

  // For [Options::interrupt]: a script that got somewhere starts anew, and time
  // the host spent does not count.
  void restartClock() { state_->began = Clock::now(); }
  void leaveOut(Clock::duration time) { state_->began += time; }

 private:
  struct Free
  {
    void operator()(WrenVM* vm) const { wrenFreeVM(vm); }
  };

  // The VM's callbacks use it until the VM is gone.
  std::unique_ptr<detail::State> state_;
  std::unique_ptr<WrenVM, Free> vm_;
};

}  // namespace wren

#endif
