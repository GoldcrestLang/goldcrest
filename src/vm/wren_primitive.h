#ifndef wren_primitive_h
#define wren_primitive_h

#include "wren_vm.h"

// Binds the primitive method with the signature [name] (in Wren) implemented by
// [function] to [classObj].
void primitive(WrenVM* vm, ObjClass* classObj, std::string_view name,
               Primitive function, MethodType type = MethodType::Primitive);

// Makes [value] what a primitive with [args] returns.
inline bool result(Value* args, Value value)
{
  args[0] = value;
  return true;
}

template <typename T>
bool result(Value* args, T value) { return result(args, Value(value)); }

// Makes a primitive fail with the runtime error [message], which [args] are
// formatted into.
template <typename... Args>
bool fail(WrenVM* vm, std::string_view message, Args... args)
{
  vm->fiber->error = Value(ObjString::format(vm, message, args...));
  return false;
}

// The 32 bits that bitwise operators work on. The detour by way of a wider
// integer is for negative numbers: converting them to an unsigned one right away
// is undefined, and does give other results on other processors.
inline uint32_t toBits(double num)
{
  return static_cast<uint32_t>(static_cast<int64_t>(num));
}

// Validates that the given [arg] is a function. Returns true if it is. If not,
// reports an error and returns false.
bool validateFn(WrenVM* vm, Value arg, const char* argName);

// Validates that the given [arg] is a Num. Returns true if it is. If not,
// reports an error and returns false.
bool validateNum(WrenVM* vm, Value arg, const char* argName);

// Validates that [value] is an integer. Returns true if it is. If not, reports
// an error and returns false.
bool validateIntValue(WrenVM* vm, double value, const char* argName);

// Validates that the given [arg] is an integer. Returns true if it is. If not,
// reports an error and returns false.
bool validateInt(WrenVM* vm, Value arg, const char* argName);

// Validates that [arg] is a valid object for use as a map key. Returns true if
// it is. If not, reports an error and returns false.
bool validateKey(WrenVM* vm, Value arg);

// Validates that the argument at [argIndex] is an integer within `[0, count)`.
// Also allows negative indices which map backwards from the end. Returns the
// valid positive index value. If invalid, reports an error and returns
// `UINT32_MAX`.
uint32_t validateIndex(WrenVM* vm, Value arg, uint32_t count,
                       const char* argName);

// Validates that the given [arg] is a String. Returns true if it is. If not,
// reports an error and returns false.
bool validateString(WrenVM* vm, Value arg, const char* argName);

// Given a [range] and the [length] of the object being operated on, determines
// the series of elements that should be chosen from the underlying object.
// Handles ranges that count backwards from the end as well as negative ranges.
//
// Returns the index from which the range should start or `UINT32_MAX` if the
// range is invalid. After calling, [length] will be updated with the number of
// elements in the resulting sequence. [step] will be direction that the range
// is going: `1` if the range is increasing from the start index or `-1` if the
// range is decreasing.
uint32_t calculateRange(WrenVM* vm, ObjRange* range, uint32_t* length,
                        int* step);

#endif
