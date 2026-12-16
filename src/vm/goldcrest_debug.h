#ifndef goldcrest_debug_h
#define goldcrest_debug_h

#include "goldcrest_value.h"
#include "goldcrest_vm.h"

// Prints the stack trace for the current fiber.
//
// Used when a fiber throws a runtime error which is not caught.
void goldcrestDebugPrintStackTrace(GoldcrestVM* vm);

// The "dump" functions are used for debugging Goldcrest itself. Normal code
// paths will not call them unless one of the various DEBUG_ flags is enabled.

// Prints a representation of [value] to stdout.
void goldcrestDumpValue(Value value);

// Prints a representation of the bytecode for [fn] at instruction [i].
int goldcrestDumpInstruction(GoldcrestVM* vm, ObjFn* fn, int i);

// Prints the disassembled code for [fn] to stdout.
void goldcrestDumpCode(GoldcrestVM* vm, ObjFn* fn);

// Prints the contents of the current stack for [fiber] to stdout.
void goldcrestDumpStack(ObjFiber* fiber);

#endif
