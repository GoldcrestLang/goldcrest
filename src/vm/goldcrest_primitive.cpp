#include "goldcrest_primitive.h"

#include <cmath>

void primitive(GoldcrestVM* vm, ObjClass* classObj, std::string_view name,
               Primitive function, MethodType type)
{
  classObj->bindMethod(vm->methodSymbol(name), Method(function, type));
}

// Validates that [value] is an integer within `[0, count)`. Also allows
// negative indices which map backwards from the end. Returns the valid positive
// index value. If invalid, reports an error and returns `UINT32_MAX`.
static uint32_t validateIndexValue(GoldcrestVM* vm, uint32_t count, double value,
                                   const char* argName)
{
  if (!validateIntValue(vm, value, argName)) return UINT32_MAX;

  // Negative indices count from the end.
  if (value < 0) value = count + value;

  // Check bounds.
  if (value >= 0 && value < count) return (uint32_t)value;

  vm->fiber->error = Value(ObjString::format(vm, "{} out of bounds.", argName));
  return UINT32_MAX;
}

bool validateFn(GoldcrestVM* vm, Value arg, const char* argName)
{
  if (arg.is<ObjClosure>()) return true;
  return fail(vm, "{} must be a function.", argName);
}

bool validateNum(GoldcrestVM* vm, Value arg, const char* argName)
{
  if (arg.isNum()) return true;
  return fail(vm, "{} must be a number.", argName);
}

bool validateIntValue(GoldcrestVM* vm, double value, const char* argName)
{
  if (std::trunc(value) == value) return true;
  return fail(vm, "{} must be an integer.", argName);
}

bool validateInt(GoldcrestVM* vm, Value arg, const char* argName)
{
  // Make sure it's a number first.
  if (!validateNum(vm, arg, argName)) return false;
  return validateIntValue(vm, arg.asNum(), argName);
}

bool validateKey(GoldcrestVM* vm, Value arg)
{
  if (ObjMap::isValidKey(arg)) return true;

  return fail(vm, "Key must be a value type.");
}

uint32_t validateIndex(GoldcrestVM* vm, Value arg, uint32_t count,
                       const char* argName)
{
  if (!validateNum(vm, arg, argName)) return UINT32_MAX;
  return validateIndexValue(vm, count, arg.asNum(), argName);
}

bool validateString(GoldcrestVM* vm, Value arg, const char* argName)
{
  if (arg.is<ObjString>()) return true;
  return fail(vm, "{} must be a string.", argName);
}

uint32_t calculateRange(GoldcrestVM* vm, ObjRange* range, uint32_t* length,
                        int* step)
{
  *step = 0;

  // Edge case: an empty range is allowed at the end of a sequence. This way,
  // list[0..-1] and list[0...list.count] can be used to copy a list even when
  // empty.
  if (range->from == *length &&
      range->to == (range->isInclusive ? -1.0 : (double)*length))
  {
    *length = 0;
    return 0;
  }

  uint32_t from = validateIndexValue(vm, *length, range->from, "Range start");
  if (from == UINT32_MAX) return UINT32_MAX;

  // Bounds check the end manually to handle exclusive ranges.
  double value = range->to;
  if (!validateIntValue(vm, value, "Range end")) return UINT32_MAX;

  // Negative indices count from the end.
  if (value < 0) value = *length + value;

  // Convert the exclusive range to an inclusive one.
  if (!range->isInclusive)
  {
    // An exclusive range with the same start and end points is empty.
    if (value == from)
    {
      *length = 0;
      return from;
    }

    // Shift the endpoint to make it inclusive, handling both increasing and
    // decreasing ranges.
    value += value >= from ? -1 : 1;
  }

  // Check bounds.
  if (value < 0 || value >= *length)
  {
    vm->fiber->error = Value(ObjString::create(vm, "Range end out of bounds."));
    return UINT32_MAX;
  }

  uint32_t to = (uint32_t)value;
  *length = abs((int)(from - to)) + 1;
  *step = from < to ? 1 : -1;
  return from;
}
