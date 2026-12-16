#ifndef goldcrest_common_h
#define goldcrest_common_h

// This header contains macros and defines used across the entire Goldcrest
// implementation. In particular, it contains "configuration" defines that
// control how Goldcrest works. Some of these are only used while hacking on
// Goldcrest itself.
//
// This header is *not* intended to be included by code outside of Goldcrest
// itself.

#include <cstdint>
#include <cstdlib>

// These flags let you control some details of the interpreter's implementation.
// Usually they trade-off a bit of portability for speed. They default to the
// most efficient behavior.

// If true, then Goldcrest uses a NaN-tagged double for its core value
// representation. Otherwise, it uses a larger more conventional struct. The
// former is significantly faster and more compact. The latter is useful for
// debugging and may be more portable.
//
// Defaults to on.
#ifndef GOLDCREST_NAN_TAGGING
  #define GOLDCREST_NAN_TAGGING 1
#endif

// If true, the VM's interpreter loop uses computed gotos. See this for more:
// http://gcc.gnu.org/onlinedocs/gcc-3.1.1/gcc/Labels-as-Values.html
// Enabling this speeds up the main dispatch loop a bit, but requires compiler
// support.
// see https://bullno1.com/blog/switched-goto for alternative
// Defaults to true on supported compilers.
#ifndef GOLDCREST_COMPUTED_GOTO
  #if defined(_MSC_VER) && !defined(__clang__)
    // No computed gotos in Visual Studio.
    #define GOLDCREST_COMPUTED_GOTO 0
  #else
    #define GOLDCREST_COMPUTED_GOTO 1
  #endif
#endif

// The VM includes a number of optional modules. You can choose to include
// these or not. By default, they are all available. To disable one, set the
// corresponding `GOLDCREST_OPT_<name>` define to `0`.
#ifndef GOLDCREST_OPT_META
  #define GOLDCREST_OPT_META 1
#endif

#ifndef GOLDCREST_OPT_RANDOM
  #define GOLDCREST_OPT_RANDOM 1
#endif

// These flags are useful for debugging and hacking on Goldcrest itself. They
// are not intended to be used for production code. They default to off.

// Set this to true to stress test the GC. It will perform a collection before
// every allocation. This is useful to ensure that memory is always correctly
// reachable.
#ifndef GOLDCREST_DEBUG_GC_STRESS
  #define GOLDCREST_DEBUG_GC_STRESS 0
#endif

// Set this to true to give every object an allocation of its own instead of a
// cell in a block: see goldcrest_heap.h. Tools that find invalid memory
// accesses see the use of an object that has been collected only then.
#ifndef GOLDCREST_DEBUG_SEPARATE_OBJECTS
  #define GOLDCREST_DEBUG_SEPARATE_OBJECTS 0
#endif

// Set this to true to log memory operations as they occur.
#ifndef GOLDCREST_DEBUG_TRACE_MEMORY
  #define GOLDCREST_DEBUG_TRACE_MEMORY 0
#endif

// Set this to true to log garbage collections as they occur.
#ifndef GOLDCREST_DEBUG_TRACE_GC
  #define GOLDCREST_DEBUG_TRACE_GC 0
#endif

// Set this to true to print out the compiled bytecode of each function.
#ifndef GOLDCREST_DEBUG_DUMP_COMPILED_CODE
  #define GOLDCREST_DEBUG_DUMP_COMPILED_CODE 0
#endif

// Set this to trace each instruction as it's executed.
#ifndef GOLDCREST_DEBUG_TRACE_INSTRUCTIONS
  #define GOLDCREST_DEBUG_TRACE_INSTRUCTIONS 0
#endif

// The maximum number of module-level variables that may be defined at one time.
// This limitation comes from the 16 bits used for the arguments to
// `CODE_LOAD_MODULE_VAR` and `CODE_STORE_MODULE_VAR`.
inline constexpr int MAX_MODULE_VARS = 65536;

// The maximum number of arguments that can be passed to a method. Note that
// this limitation is hardcoded in other places in the VM, in particular, the
// `CODE_CALL_XX` instructions assume a certain maximum number.
inline constexpr int MAX_PARAMETERS = 16;

// The maximum name of a method, not including the signature. This is an
// arbitrary but enforced maximum just so we know how long the method name
// strings need to be in the parser.
inline constexpr int MAX_METHOD_NAME = 64;

// The maximum length of a method signature. Signatures look like:
//
//     foo        // Getter.
//     foo()      // No-argument method.
//     foo(_)     // One-argument method.
//     foo(_,_)   // Two-argument method.
//     init foo() // Constructor initializer.
//
// The maximum signature length takes into account the longest method name, the
// maximum number of parameters with separators between them, "init ", and "()".
inline constexpr int MAX_METHOD_SIGNATURE =
    MAX_METHOD_NAME + (MAX_PARAMETERS * 2) + 6;

// The maximum length of an identifier. The only real reason for this limitation
// is so that error messages mentioning variables can be stack allocated.
inline constexpr int MAX_VARIABLE_NAME = 64;

// The maximum number of fields a class can have, including inherited fields.
// This is explicit in the bytecode since `CODE_CLASS` and `CODE_SUBCLASS` take
// a single byte for the number of fields. Note that it's 255 and not 256
// because creating a class takes the *number* of fields, not the *highest
// field index*.
inline constexpr int MAX_FIELDS = 255;

// The maximum number of calls that can be in progress in one fiber. Deeper
// recursion than this is a runtime error instead of using up all memory. It's
// arbitrary, and far above what a script that does return needs.
inline constexpr int MAX_CALL_FRAMES = 65536;

// How many loop iterations and calls run between two calls to the host's
// [interruptFn].
inline constexpr int INTERRUPT_INTERVAL = 4096;

// The maximum number of methods the vm can handle.
inline constexpr int MAX_METHODS = 65535;

// This is used to clearly mark flexible-sized arrays that appear at the end of
// some dynamically-allocated structs, known as the "struct hack". A zero-sized
// array is an extension of every compiler that builds Goldcrest.
inline constexpr int FLEXIBLE_ARRAY = 0;

// For a function that the interpreter loop calls, but rarely. Put inside of the
// loop, its code would take registers from the instructions that matter. And for
// one that needs much room on the stack, called from one that recurses.
#if defined( _MSC_VER ) && !defined( __clang__ )
  #define NOINLINE [[msvc::noinline]]
#else
  #define NOINLINE [[gnu::noinline]]
#endif

// Assertions are used to validate program invariants. They indicate things the
// program expects to be true about its internal state during execution. If an
// assertion fails, there is a bug in Goldcrest.
//
// Assertions add significant overhead, so are only enabled in debug builds.
#ifdef DEBUG

  #include <cstdio>

  #define ASSERT(condition, message)                                           \
      do                                                                       \
      {                                                                        \
        if (!(condition))                                                      \
        {                                                                      \
          fprintf(stderr, "[%s:%d] Assert failed in %s(): %s\n",               \
              __FILE__, __LINE__, __func__, message);                          \
          abort();                                                             \
        }                                                                      \
      } while (false)

  // Indicates that we know execution should never reach this point in the
  // program. In debug mode, we assert this fact because it's a bug to get here.
  //
  // In release mode, we use compiler-specific built in functions to tell the
  // compiler the code can't be reached. This avoids "missing return" warnings
  // in some cases and also lets it perform some optimizations by assuming the
  // code is never reached.
  #define UNREACHABLE()                                                        \
      do                                                                       \
      {                                                                        \
        fprintf(stderr, "[%s:%d] This code should not be reached in %s()\n",   \
            __FILE__, __LINE__, __func__);                                     \
        abort();                                                               \
      } while (false)

#else

  #define ASSERT(condition, message) do { } while (false)

  // Tell the compiler that this part of the code will never be reached.
  #if defined( _MSC_VER )
    #define UNREACHABLE() __assume(0)
  #elif (__GNUC__ > 4 || (__GNUC__ == 4 && __GNUC_MINOR__ >= 5))
    #define UNREACHABLE() __builtin_unreachable()
  #else
    #define UNREACHABLE()
  #endif

#endif

#endif
