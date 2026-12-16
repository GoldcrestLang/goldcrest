#include <algorithm>
#include <cctype>
#include <cerrno>
#include <cmath>
#include <ctime>
#include <limits>
#include <numbers>

#include "goldcrest_common.h"
#include "goldcrest_core.h"
#include "goldcrest_format.h"
#include "goldcrest_primitive.h"
#include "goldcrest_value.h"

#include "goldcrest_core.crest.inc"

static bool bool_not(GoldcrestVM* vm, Value* args)
{
  return result(args, !args[0].asBool());
}

static bool bool_toString(GoldcrestVM* vm, Value* args)
{
  return result(args,
                ObjString::create(vm, args[0].asBool() ? "true" : "false"));
}

static bool class_name(GoldcrestVM* vm, Value* args)
{
  return result(args, args[0].as<ObjClass>()->name);
}

static bool class_supertype(GoldcrestVM* vm, Value* args)
{
  ObjClass* classObj = args[0].as<ObjClass>();

  // Object has no superclass.
  if (classObj->superclass == nullptr) return result(args, NULL_VAL);

  return result(args, classObj->superclass);
}

static bool class_toString(GoldcrestVM* vm, Value* args)
{
  return result(args, args[0].as<ObjClass>()->name);
}

static bool class_attributes(GoldcrestVM* vm, Value* args)
{
  return result(args, args[0].as<ObjClass>()->attributes);
}

static bool fiber_new(GoldcrestVM* vm, Value* args)
{
  if (!validateFn(vm, args[1], "Argument")) return false;

  ObjClosure* closure = args[1].as<ObjClosure>();
  if (closure->fn->arity > 1)
  {
    return fail(vm, "Function cannot take more than one parameter.");
  }

  return result(args, ObjFiber::create(vm, closure));
}

static bool fiber_abort(GoldcrestVM* vm, Value* args)
{
  vm->fiber->error = args[1];

  // If the error is explicitly null, it's not really an abort.
  return args[1].isNull();
}

// Transfer execution to [fiber] coming from the current fiber whose stack has
// [args].
//
// [isCall] is true if [fiber] is being called and not transferred.
//
// [hasValue] is true if a value in [args] is being passed to the new fiber.
// Otherwise, `null` is implicitly being passed.
static bool runFiber(GoldcrestVM* vm, ObjFiber* fiber, Value* args, bool isCall,
                     bool hasValue, const char* verb)
{

  if (fiber->hasError())
  {
    return fail(vm, "Cannot {} an aborted fiber.", verb);
  }

  if (isCall)
  {
    // You can't call a called fiber, but you can transfer directly to it,
    // which is why this check is gated on `isCall`. This way, after resuming a
    // suspended fiber, it will run and then return to the fiber that called it
    // and so on.
    if (fiber->caller != nullptr) return fail(vm, "Fiber has already been called.");

    if (fiber->state == FiberState::Root) return fail(vm, "Cannot call root fiber.");
  }

  if (fiber->numFrames == 0)
  {
    return fail(vm, "Cannot {} a finished fiber.", verb);
  }

  // The frame of the running fiber does not know how far it is.
  const bool isStarted = fiber == vm->fiber || fiber->numFrames > 1 ||
      fiber->frames[0].ip != fiber->frames[0].closure->fn->code.data;

  if (isCall)
  {
    // One that was transferred to has no caller, but can still be waiting for
    // this one. It would have to return to itself in the end.
    if (isStarted && fiber->isWaitingFor(vm->fiber))
    {
      return fail(vm, "Fiber has already been called.");
    }

    // Remember who ran it.
    fiber->caller = vm->fiber;
  }

  // When the calling fiber resumes, we'll store the result of the call in its
  // stack. If the call has two arguments (the fiber and the value), we only
  // need one slot for the result, so discard the other slot now.
  if (hasValue) vm->fiber->stackTop--;

  if (!isStarted)
  {
    // The fiber is being started for the first time. If its function takes a
    // parameter, bind an argument to it.
    if (fiber->frames[0].closure->fn->arity == 1)
    {
      fiber->stackTop[0] = hasValue ? args[1] : NULL_VAL;
      fiber->stackTop++;
    }
  }
  else
  {
    // The fiber is being resumed, make yield() or transfer() return the result.
    fiber->stackTop[-1] = hasValue ? args[1] : NULL_VAL;
  }

  vm->fiber = fiber;
  return false;
}

static bool fiber_call(GoldcrestVM* vm, Value* args)
{
  return runFiber(vm, args[0].as<ObjFiber>(), args, true, false, "call");
}

static bool fiber_call1(GoldcrestVM* vm, Value* args)
{
  return runFiber(vm, args[0].as<ObjFiber>(), args, true, true, "call");
}

static bool fiber_current(GoldcrestVM* vm, Value* args)
{
  return result(args, vm->fiber);
}

static bool fiber_error(GoldcrestVM* vm, Value* args)
{
  return result(args, args[0].as<ObjFiber>()->error);
}

static bool fiber_isDone(GoldcrestVM* vm, Value* args)
{
  ObjFiber* runFiber = args[0].as<ObjFiber>();
  return result(args, runFiber->numFrames == 0 || runFiber->hasError());
}

static bool fiber_suspend(GoldcrestVM* vm, Value* args)
{
  // Switching to a null fiber tells the interpreter to stop and exit.
  vm->fiber = nullptr;
  vm->apiStack = nullptr;
  return false;
}

static bool fiber_transfer(GoldcrestVM* vm, Value* args)
{
  return runFiber(vm, args[0].as<ObjFiber>(), args, false, false, "transfer to");
}

static bool fiber_transfer1(GoldcrestVM* vm, Value* args)
{
  return runFiber(vm, args[0].as<ObjFiber>(), args, false, true, "transfer to");
}

static bool fiber_transferError(GoldcrestVM* vm, Value* args)
{
  runFiber(vm, args[0].as<ObjFiber>(), args, false, true, "transfer to");
  vm->fiber->error = args[1];
  return false;
}

static bool fiber_try(GoldcrestVM* vm, Value* args)
{
  runFiber(vm, args[0].as<ObjFiber>(), args, true, false, "try");

  // If we're switching to a valid fiber to try, remember that we're trying it.
  if (!vm->fiber->hasError()) vm->fiber->state = FiberState::Try;
  return false;
}

static bool fiber_try1(GoldcrestVM* vm, Value* args)
{
  runFiber(vm, args[0].as<ObjFiber>(), args, true, true, "try");

  // If we're switching to a valid fiber to try, remember that we're trying it.
  if (!vm->fiber->hasError()) vm->fiber->state = FiberState::Try;
  return false;
}

static bool fiber_yield(GoldcrestVM* vm, Value* args)
{
  ObjFiber* current = vm->fiber;
  vm->fiber = current->takeCaller();
  current->state = FiberState::Other;

  if (vm->fiber != nullptr)
  {
    // Make the caller's run method return null.
    vm->fiber->stackTop[-1] = NULL_VAL;
  }

  return false;
}

static bool fiber_yield1(GoldcrestVM* vm, Value* args)
{
  ObjFiber* current = vm->fiber;
  vm->fiber = current->takeCaller();
  current->state = FiberState::Other;

  // Make the caller's run method return the argument passed to yield.
  if (vm->fiber != nullptr) vm->fiber->stackTop[-1] = args[1];

  // When the yielding fiber resumes, we'll store the result of the yield
  // call in its stack. Since Fiber.yield(value) has two arguments (the Fiber
  // class and the value) and we only need one slot for the result, discard
  // the other slot now.
  current->stackTop--;

  return false;
}

static bool fn_new(GoldcrestVM* vm, Value* args)
{
  if (!validateFn(vm, args[1], "Argument")) return false;

  // The block argument is already a function, so just return it.
  return result(args, args[1]);
}

static bool fn_arity(GoldcrestVM* vm, Value* args)
{
  return result(args, args[0].as<ObjClosure>()->fn->arity);
}

// Fn.call() with as many arguments as [numArgs].
template <int numArgs>
static bool fn_call(GoldcrestVM* vm, Value* args)
{
  ObjClosure* closure = args[0].as<ObjClosure>();

  // Discard the arguments the function doesn't take. Its local variables live
  // right after its parameters, so anything left there would end up in them.
  int arity = closure->fn->arity;
  vm->fiber->stackTop -= numArgs - arity;

  // +1 to include the function itself.
  vm->fiber->call(closure, arity + 1);
  return false;
}

static bool fn_toString(GoldcrestVM* vm, Value* args)
{
  return result(args, ObjString::create(vm, "<fn>"));
}

// Creates a new list of size args[1], with all elements initialized to args[2].
static bool list_filled(GoldcrestVM* vm, Value* args)
{
  if (!validateInt(vm, args[1], "Size")) return false;
  if (args[1].asNum() < 0) return fail(vm, "Size cannot be negative.");
  if (args[1].asNum() > INT32_MAX) return fail(vm, "Size is too large.");

  uint32_t size = static_cast<uint32_t>(args[1].asNum());
  ObjList* list = ObjList::create(vm, size);

  for (uint32_t i = 0; i < size; i++)
  {
    list->elements[i] = args[2];
  }

  return result(args, list);
}

static bool list_new(GoldcrestVM* vm, Value* args)
{
  return result(args, ObjList::create(vm));
}

static bool list_add(GoldcrestVM* vm, Value* args)
{
  args[0].as<ObjList>()->elements.write(args[1]);
  return result(args, args[1]);
}

// Adds an element to the list and then returns the list itself. This is called
// by the compiler when compiling list literals instead of using add() to
// minimize stack churn.
static bool list_addCore(GoldcrestVM* vm, Value* args)
{
  args[0].as<ObjList>()->elements.write(args[1]);

  // Return the list.
  return result(args, args[0]);
}

static bool list_clear(GoldcrestVM* vm, Value* args)
{
  args[0].as<ObjList>()->elements.clear();
  return result(args, NULL_VAL);
}

static bool list_count(GoldcrestVM* vm, Value* args)
{
  return result(args, args[0].as<ObjList>()->elements.count);
}

static bool list_insert(GoldcrestVM* vm, Value* args)
{
  ObjList* list = args[0].as<ObjList>();

  // count + 1 here so you can "insert" at the very end.
  uint32_t index = validateIndex(vm, args[1], list->elements.count + 1,
                                 "Index");
  if (index == UINT32_MAX) return false;

  list->insert(index, args[2]);
  return result(args, args[2]);
}

static bool list_iterate(GoldcrestVM* vm, Value* args)
{
  ObjList* list = args[0].as<ObjList>();

  // If we're starting the iteration, return the first index.
  if (args[1].isNull())
  {
    if (list->elements.count == 0) return result(args, FALSE_VAL);
    return result(args, 0);
  }

  if (!validateInt(vm, args[1], "Iterator")) return false;

  // Stop if we're out of bounds.
  double index = args[1].asNum();
  if (index < 0 || index >= list->elements.count - 1) return result(args, FALSE_VAL);

  // Otherwise, move to the next index.
  return result(args, index + 1);
}

static bool list_iteratorValue(GoldcrestVM* vm, Value* args)
{
  ObjList* list = args[0].as<ObjList>();
  uint32_t index = validateIndex(vm, args[1], list->elements.count, "Iterator");
  if (index == UINT32_MAX) return false;

  return result(args, list->elements[index]);
}

// Concatenates the elements, which must be strings, with the argument between
// them.
static bool list_joinStrings(GoldcrestVM* vm, Value* args)
{
  const ObjList* list = args[0].as<ObjList>();
  for (Value element : list->elements)
  {
    if (!validateString(vm, element, "Right operand")) return false;
  }

  if (list->elements.count > 1 && !validateString(vm, args[1], "Right operand"))
  {
    return false;
  }

  const std::string_view separator = list->elements.count > 1
      ? args[1].as<ObjString>()->text() : std::string_view();
  return result(args, ObjString::join(vm, list, separator));
}

static bool list_removeAt(GoldcrestVM* vm, Value* args)
{
  ObjList* list = args[0].as<ObjList>();
  uint32_t index = validateIndex(vm, args[1], list->elements.count, "Index");
  if (index == UINT32_MAX) return false;

  return result(args, list->removeAt(index));
}

static bool list_removeValue(GoldcrestVM* vm, Value* args) {
  ObjList* list = args[0].as<ObjList>();
  int index = list->indexOf(args[1]);
  if(index == -1) return result(args, NULL_VAL);
  return result(args, list->removeAt(index));
}

// Whether the list has an element that is equal to the argument, or null when
// only the script can tell: its classes may have an == of their own.
static bool list_containsValue(GoldcrestVM* vm, Value* args)
{
  const ObjList* list = args[0].as<ObjList>();
  const Value value = args[1];

  // Numbers are compared as such: 0 is equal to -0, and NaN not to itself.
  if (value.isNum())
  {
    const double number = value.asNum();
    return result(args, std::ranges::any_of(list->elements, [=](Value element)
    {
      return element.isNum() && element.asNum() == number;
    }));
  }

  if (value.is<ObjInstance>() || value.is<ObjForeign>() || value.is<ObjClass>())
  {
    return result(args, NULL_VAL);
  }

  return result(args, list->indexOf(value) != -1);
}

static bool list_indexOf(GoldcrestVM* vm, Value* args)
{
  ObjList* list = args[0].as<ObjList>();
  return result(args, list->indexOf(args[1]));
}

static bool list_swap(GoldcrestVM* vm, Value* args)
{
  ObjList* list = args[0].as<ObjList>();
  uint32_t indexA = validateIndex(vm, args[1], list->elements.count, "Index 0");
  if (indexA == UINT32_MAX) return false;
  uint32_t indexB = validateIndex(vm, args[2], list->elements.count, "Index 1");
  if (indexB == UINT32_MAX) return false;

  Value a = list->elements[indexA];
  list->elements[indexA] = list->elements[indexB];
  list->elements[indexB] = a;

  return result(args, NULL_VAL);
}

static bool list_subscript(GoldcrestVM* vm, Value* args)
{
  ObjList* list = args[0].as<ObjList>();

  if (args[1].isNum())
  {
    uint32_t index = validateIndex(vm, args[1], list->elements.count,
                                   "Subscript");
    if (index == UINT32_MAX) return false;

    return result(args, list->elements[index]);
  }

  if (!args[1].is<ObjRange>())
  {
    return fail(vm, "Subscript must be a number or a range.");
  }

  int step;
  uint32_t count = list->elements.count;
  uint32_t start = calculateRange(vm, args[1].as<ObjRange>(), &count, &step);
  if (start == UINT32_MAX) return false;

  ObjList* elements = ObjList::create(vm, count);
  for (uint32_t i = 0; i < count; i++)
  {
    elements->elements[i] = list->elements[start + i * step];
  }

  return result(args, elements);
}

static bool list_subscriptSetter(GoldcrestVM* vm, Value* args)
{
  ObjList* list = args[0].as<ObjList>();
  uint32_t index = validateIndex(vm, args[1], list->elements.count,
                                 "Subscript");
  if (index == UINT32_MAX) return false;

  list->elements[index] = args[2];
  return result(args, args[2]);
}

static bool map_new(GoldcrestVM* vm, Value* args)
{
  return result(args, ObjMap::create(vm));
}

static bool map_subscript(GoldcrestVM* vm, Value* args)
{
  if (!validateKey(vm, args[1])) return false;

  ObjMap* map = args[0].as<ObjMap>();
  Value value = map->get(args[1]);
  if (value.isUndefined()) return result(args, NULL_VAL);

  return result(args, value);
}

static bool map_subscriptSetter(GoldcrestVM* vm, Value* args)
{
  if (!validateKey(vm, args[1])) return false;

  args[0].as<ObjMap>()->set(args[1], args[2]);
  return result(args, args[2]);
}

// Adds an entry to the map and then returns the map itself. This is called by
// the compiler when compiling map literals instead of using [_]=(_) to
// minimize stack churn.
static bool map_addCore(GoldcrestVM* vm, Value* args)
{
  if (!validateKey(vm, args[1])) return false;

  args[0].as<ObjMap>()->set(args[1], args[2]);

  // Return the map itself.
  return result(args, args[0]);
}

static bool map_clear(GoldcrestVM* vm, Value* args)
{
  args[0].as<ObjMap>()->clear();
  return result(args, NULL_VAL);
}

static bool map_containsKey(GoldcrestVM* vm, Value* args)
{
  if (!validateKey(vm, args[1])) return false;

  return result(args, !args[0].as<ObjMap>()->get(args[1]).isUndefined());
}

static bool map_count(GoldcrestVM* vm, Value* args)
{
  return result(args, args[0].as<ObjMap>()->count);
}

static bool map_iterate(GoldcrestVM* vm, Value* args)
{
  ObjMap* map = args[0].as<ObjMap>();

  if (map->count == 0) return result(args, FALSE_VAL);

  // If we're starting the iteration, start at the first used entry.
  uint32_t index = map->first;

  // Otherwise, start one past the last entry we stopped at.
  if (!args[1].isNull())
  {
    if (!validateInt(vm, args[1], "Iterator")) return false;

    const double previous = args[1].asNum();
    if (previous < 0 || previous >= map->used) return result(args, FALSE_VAL);

    // Advance the iterator.
    index = static_cast<uint32_t>(previous) + 1;
  }

  // Find an entry that was not removed, if any.
  for (; index < map->used; index++)
  {
    if (!map->entries[index].key.isUndefined()) return result(args, index);
  }

  // If we get here, walked all of the entries.
  return result(args, FALSE_VAL);
}

static bool map_remove(GoldcrestVM* vm, Value* args)
{
  if (!validateKey(vm, args[1])) return false;

  return result(args, args[0].as<ObjMap>()->remove(args[1]));
}

static bool map_keyIteratorValue(GoldcrestVM* vm, Value* args)
{
  ObjMap* map = args[0].as<ObjMap>();
  uint32_t index = validateIndex(vm, args[1], map->used, "Iterator");
  if (index == UINT32_MAX) return false;

  const MapEntry& entry = map->entries[index];
  if (entry.key.isUndefined())
  {
    return fail(vm, "Invalid map iterator.");
  }

  return result(args, entry.key);
}

static bool map_valueIteratorValue(GoldcrestVM* vm, Value* args)
{
  ObjMap* map = args[0].as<ObjMap>();
  uint32_t index = validateIndex(vm, args[1], map->used, "Iterator");
  if (index == UINT32_MAX) return false;

  const MapEntry& entry = map->entries[index];
  if (entry.key.isUndefined())
  {
    return fail(vm, "Invalid map iterator.");
  }

  return result(args, entry.value);
}

static bool null_not(GoldcrestVM* vm, Value* args)
{
  return result(args, TRUE_VAL);
}

static bool null_toString(GoldcrestVM* vm, Value* args)
{
  return result(args, ObjString::create(vm, "null"));
}

static bool num_fromString(GoldcrestVM* vm, Value* args)
{
  if (!validateString(vm, args[1], "Argument")) return false;

  ObjString* string = args[1].as<ObjString>();

  // Corner case: Can't parse an empty string.
  if (string->length == 0) return result(args, NULL_VAL);

  errno = 0;
  char* end;
  double number = std::strtod(string->value, &end);

  // Skip past any trailing whitespace.
  while (*end != '\0' && std::isspace((unsigned char)*end)) end++;

  if (errno == ERANGE) return fail(vm, "Number literal is too large.");

  // We must have consumed the entire string. Otherwise, it contains non-number
  // characters and we can't parse it.
  if (end < string->value + string->length) return result(args, NULL_VAL);

  return result(args, number);
}

// Primitives on Num that do what [function] does: without arguments, with the
// receiver, and with the receiver and the right operand.
template <auto function>
static bool num_constant(GoldcrestVM* vm, Value* args)
{
  return result(args, function());
}

template <auto function>
static bool num_unary(GoldcrestVM* vm, Value* args)
{
  return result(args, function(args[0].asNum()));
}

template <auto function>
static bool num_infix(GoldcrestVM* vm, Value* args)
{
  if (!validateNum(vm, args[1], "Right operand")) return false;
  return result(args, function(args[0].asNum(), args[1].asNum()));
}

// An infix operator on the bits of numbers.
template <auto function>
static bool num_bitwise(GoldcrestVM* vm, Value* args)
{
  if (!validateNum(vm, args[1], "Right operand")) return false;
  return result(args, function(toBits(args[0].asNum()),
                               toBits(args[1].asNum())));
}

static bool num_eqeq(GoldcrestVM* vm, Value* args)
{
  if (!args[1].isNum()) return result(args, FALSE_VAL);
  return result(args, args[0].asNum() == args[1].asNum());
}

static bool num_bangeq(GoldcrestVM* vm, Value* args)
{
  if (!args[1].isNum()) return result(args, TRUE_VAL);
  return result(args, args[0].asNum() != args[1].asNum());
}

static bool num_dotDot(GoldcrestVM* vm, Value* args)
{
  if (!validateNum(vm, args[1], "Right hand side of range")) return false;

  double from = args[0].asNum();
  double to = args[1].asNum();
  return result(args, ObjRange::create(vm, from, to, true));
}

static bool num_dotDotDot(GoldcrestVM* vm, Value* args)
{
  if (!validateNum(vm, args[1], "Right hand side of range")) return false;

  double from = args[0].asNum();
  double to = args[1].asNum();
  return result(args, ObjRange::create(vm, from, to, false));
}

static bool num_atan2(GoldcrestVM* vm, Value* args)
{
  if (!validateNum(vm, args[1], "x value")) return false;

  return result(args, std::atan2(args[0].asNum(), args[1].asNum()));
}

static bool num_min(GoldcrestVM* vm, Value* args)
{
  if (!validateNum(vm, args[1], "Other value")) return false;

  double value = args[0].asNum();
  double other = args[1].asNum();
  return result(args, value <= other ? value : other);
}

static bool num_max(GoldcrestVM* vm, Value* args)
{
  if (!validateNum(vm, args[1], "Other value")) return false;

  double value = args[0].asNum();
  double other = args[1].asNum();
  return result(args, value > other ? value : other);
}

static bool num_clamp(GoldcrestVM* vm, Value* args)
{
  if (!validateNum(vm, args[1], "Min value")) return false;
  if (!validateNum(vm, args[2], "Max value")) return false;

  double value = args[0].asNum();
  double min = args[1].asNum();
  double max = args[2].asNum();
  double clamped = (value < min) ? min : ((value > max) ? max : value);
  return result(args, clamped);
}

static bool num_pow(GoldcrestVM* vm, Value* args)
{
  if (!validateNum(vm, args[1], "Power value")) return false;

  return result(args, std::pow(args[0].asNum(), args[1].asNum()));
}

static bool num_fraction(GoldcrestVM* vm, Value* args)
{
  double unused;
  return result(args, std::modf(args[0].asNum() , &unused));
}

static bool num_isInteger(GoldcrestVM* vm, Value* args)
{
  double value = args[0].asNum();
  if (std::isnan(value) || std::isinf(value)) return result(args, FALSE_VAL);
  return result(args, std::trunc(value) == value);
}

static bool num_sign(GoldcrestVM* vm, Value* args)
{
  double value = args[0].asNum();
  return result(args, (value > 0) - (value < 0));
}

static bool num_toString(GoldcrestVM* vm, Value* args)
{
  return result(args, ObjString::fromNumber(vm, args[0].asNum()));
}

// The format in [arg], which is the argument of "format(_)". If it is none, that
// is the error.
static std::optional<Format> validateFormat(GoldcrestVM* vm, Value arg)
{
  if (!validateString(vm, arg, "Format")) return std::nullopt;

  const std::optional<Format> format = Format::parse(arg.as<ObjString>()->text());
  if (!format) fail(vm, "Invalid format '{}'.", arg.as<ObjString>()->text());
  return format;
}

static bool num_format(GoldcrestVM* vm, Value* args)
{
  const std::optional<Format> format = validateFormat(vm, args[1]);
  if (!format) return false;

  const double value = args[0].asNum();
  if (format->isForIntegers() &&
      (std::trunc(value) != value || std::fabs(value) >= 0x1p64))
  {
    return fail(vm, "Format '{}' is only for integers.",
                args[1].as<ObjString>()->text());
  }
  return result(args, ObjString::create(vm, format->write(value)));
}

static bool object_same(GoldcrestVM* vm, Value* args)
{
  return result(args, args[1].equals(args[2]));
}

static bool object_not(GoldcrestVM* vm, Value* args)
{
  return result(args, FALSE_VAL);
}

static bool object_eqeq(GoldcrestVM* vm, Value* args)
{
  return result(args, args[0].equals(args[1]));
}

static bool object_bangeq(GoldcrestVM* vm, Value* args)
{
  return result(args, !args[0].equals(args[1]));
}

static bool object_is(GoldcrestVM* vm, Value* args)
{
  if (!args[1].is<ObjClass>())
  {
    return fail(vm, "Right operand must be a class.");
  }

  ObjClass *classObj = vm->classOf(args[0]);
  ObjClass *baseClassObj = args[1].as<ObjClass>();

  // Walk the superclass chain looking for the class.
  do
  {
    if (baseClassObj == classObj) return result(args, true);

    classObj = classObj->superclass;
  }
  while (classObj != nullptr);

  return result(args, false);
}

static bool object_toString(GoldcrestVM* vm, Value* args)
{
  Obj* obj = args[0].asObj();
  return result(args, ObjString::format(vm, "instance of {}",
                                        obj->classObj->name));
}

static bool object_type(GoldcrestVM* vm, Value* args)
{
  return result(args, vm->classOf(args[0]));
}

static bool range_from(GoldcrestVM* vm, Value* args)
{
  return result(args, args[0].as<ObjRange>()->from);
}

static bool range_to(GoldcrestVM* vm, Value* args)
{
  return result(args, args[0].as<ObjRange>()->to);
}

static bool range_min(GoldcrestVM* vm, Value* args)
{
  ObjRange* range = args[0].as<ObjRange>();
  return result(args, std::fmin(range->from, range->to));
}

static bool range_max(GoldcrestVM* vm, Value* args)
{
  ObjRange* range = args[0].as<ObjRange>();
  return result(args, std::fmax(range->from, range->to));
}

static bool range_isInclusive(GoldcrestVM* vm, Value* args)
{
  return result(args, args[0].as<ObjRange>()->isInclusive);
}

static bool range_iterate(GoldcrestVM* vm, Value* args)
{
  ObjRange* range = args[0].as<ObjRange>();

  // Start the iteration.
  if (args[1].isNull()) return result(args, range->iterate());

  if (!validateNum(vm, args[1], "Iterator")) return false;

  return result(args, range->iterate(args[1].asNum()));
}

static bool range_iteratorValue(GoldcrestVM* vm, Value* args)
{
  // Assume the iterator is a number so that is the value of the range.
  return result(args, args[1]);
}

static bool range_toString(GoldcrestVM* vm, Value* args)
{
  ObjRange* range = args[0].as<ObjRange>();

  ObjString* from = ObjString::fromNumber(vm, range->from);
  Root fromRoot(vm, from);

  ObjString* to = ObjString::fromNumber(vm, range->to);
  Root toRoot(vm, to);

  return result(args, ObjString::format(vm, "{}{}{}", from,
                                        range->isInclusive ? ".." : "...", to));
}

static bool string_fromCodePoint(GoldcrestVM* vm, Value* args)
{
  if (!validateInt(vm, args[1], "Code point")) return false;

  const double codePoint = args[1].asNum();
  if (codePoint < 0)
  {
    return fail(vm, "Code point cannot be negative.");
  }
  else if (codePoint > 0x10ffff)
  {
    return fail(vm, "Code point cannot be greater than 0x10ffff.");
  }

  return result(args, ObjString::fromCodePoint(
      vm, static_cast<int>(codePoint)));
}

static bool string_fromByte(GoldcrestVM* vm, Value* args)
{
  if (!validateInt(vm, args[1], "Byte")) return false;
  const double byte = args[1].asNum();
  if (byte < 0)
  {
    return fail(vm, "Byte cannot be negative.");
  }
  else if (byte > 0xff)
  {
    return fail(vm, "Byte cannot be greater than 0xff.");
  }
  return result(args, ObjString::fromByte(vm, static_cast<uint8_t>(byte)));
}

static bool string_byteAt(GoldcrestVM* vm, Value* args)
{
  ObjString* string = args[0].as<ObjString>();

  uint32_t index = validateIndex(vm, args[1], string->length, "Index");
  if (index == UINT32_MAX) return false;

  return result(args, static_cast<uint8_t>(string->value[index]));
}

static bool string_byteCount(GoldcrestVM* vm, Value* args)
{
  return result(args, args[0].as<ObjString>()->length);
}

static bool string_codePointAt(GoldcrestVM* vm, Value* args)
{
  ObjString* string = args[0].as<ObjString>();

  uint32_t index = validateIndex(vm, args[1], string->length, "Index");
  if (index == UINT32_MAX) return false;

  // If we are in the middle of a UTF-8 sequence, indicate that.
  const uint8_t* bytes = string->bytes();
  if ((bytes[index] & 0xc0) == 0x80) return result(args, -1);

  // Decode the UTF-8 sequence.
  return result(args, utf8::decode(bytes + index, string->length - index));
}

static bool string_format(GoldcrestVM* vm, Value* args)
{
  const std::optional<Format> format = validateFormat(vm, args[1]);
  if (!format) return false;

  if (format->isForNumbers())
  {
    return fail(vm, "Format '{}' is only for numbers.",
                args[1].as<ObjString>()->text());
  }
  return result(args, ObjString::create(
      vm, format->write(args[0].as<ObjString>()->text())));
}

static bool string_contains(GoldcrestVM* vm, Value* args)
{
  if (!validateString(vm, args[1], "Argument")) return false;

  ObjString* string = args[0].as<ObjString>();
  ObjString* search = args[1].as<ObjString>();

  return result(args, string->find(search, 0) != UINT32_MAX);
}

static bool string_endsWith(GoldcrestVM* vm, Value* args)
{
  if (!validateString(vm, args[1], "Argument")) return false;

  ObjString* string = args[0].as<ObjString>();
  ObjString* search = args[1].as<ObjString>();

  return result(args, string->text().ends_with(search->text()));
}

static bool string_indexOf1(GoldcrestVM* vm, Value* args)
{
  if (!validateString(vm, args[1], "Argument")) return false;

  ObjString* string = args[0].as<ObjString>();
  ObjString* search = args[1].as<ObjString>();

  uint32_t index = string->find(search, 0);
  return result(args, index == UINT32_MAX ? -1 : static_cast<int>(index));
}

static bool string_indexOf2(GoldcrestVM* vm, Value* args)
{
  if (!validateString(vm, args[1], "Argument")) return false;

  ObjString* string = args[0].as<ObjString>();
  ObjString* search = args[1].as<ObjString>();
  uint32_t start = validateIndex(vm, args[2], string->length, "Start");
  if (start == UINT32_MAX) return false;

  uint32_t index = string->find(search, start);
  return result(args, index == UINT32_MAX ? -1 : static_cast<int>(index));
}

static bool string_iterate(GoldcrestVM* vm, Value* args)
{
  ObjString* string = args[0].as<ObjString>();

  // If we're starting the iteration, return the first index.
  if (args[1].isNull())
  {
    if (string->length == 0) return result(args, FALSE_VAL);
    return result(args, 0);
  }

  if (!validateInt(vm, args[1], "Iterator")) return false;

  const double previous = args[1].asNum();
  if (previous < 0 || previous >= string->length) return result(args, FALSE_VAL);
  uint32_t index = static_cast<uint32_t>(previous);

  // Advance to the beginning of the next character.
  do
  {
    index++;
    if (index >= string->length) return result(args, FALSE_VAL);
  } while (string->characterAt(index).empty());

  return result(args, index);
}

static bool string_iterateByte(GoldcrestVM* vm, Value* args)
{
  ObjString* string = args[0].as<ObjString>();

  // If we're starting the iteration, return the first index.
  if (args[1].isNull())
  {
    if (string->length == 0) return result(args, FALSE_VAL);
    return result(args, 0);
  }

  if (!validateInt(vm, args[1], "Iterator")) return false;

  const double previous = args[1].asNum();
  if (previous < 0 || previous >= string->length) return result(args, FALSE_VAL);
  uint32_t index = static_cast<uint32_t>(previous);

  // Advance to the next byte.
  index++;
  if (index >= string->length) return result(args, FALSE_VAL);

  return result(args, index);
}

static bool string_iteratorValue(GoldcrestVM* vm, Value* args)
{
  ObjString* string = args[0].as<ObjString>();
  uint32_t index = validateIndex(vm, args[1], string->length, "Iterator");
  if (index == UINT32_MAX) return false;

  return result(args, string->codePointAt(vm, index));
}

static bool string_startsWith(GoldcrestVM* vm, Value* args)
{
  if (!validateString(vm, args[1], "Argument")) return false;

  ObjString* string = args[0].as<ObjString>();
  ObjString* search = args[1].as<ObjString>();

  return result(args, string->text().starts_with(search->text()));
}

static bool string_plus(GoldcrestVM* vm, Value* args)
{
  if (!validateString(vm, args[1], "Right operand")) return false;
  return result(args, ObjString::concatenate(
      vm, {args[0].as<ObjString>()->text(), args[1].as<ObjString>()->text()}));
}

static bool string_subscript(GoldcrestVM* vm, Value* args)
{
  ObjString* string = args[0].as<ObjString>();

  if (args[1].isNum())
  {
    int index = validateIndex(vm, args[1], string->length, "Subscript");
    if (index == -1) return false;

    return result(args, string->codePointAt(vm, index));
  }

  if (!args[1].is<ObjRange>())
  {
    return fail(vm, "Subscript must be a number or a range.");
  }

  int step;
  uint32_t count = string->length;
  int start = calculateRange(vm, args[1].as<ObjRange>(), &count, &step);
  if (start == -1) return false;

  return result(args, ObjString::fromRange(vm, string, start, count, step));
}

static bool string_toString(GoldcrestVM* vm, Value* args)
{
  return result(args, args[0]);
}

static bool system_clock(GoldcrestVM* vm, Value* args)
{
  return result(args, static_cast<double>(std::clock()) / CLOCKS_PER_SEC);
}

static bool system_gc(GoldcrestVM* vm, Value* args)
{
  vm->collectGarbage();
  return result(args, NULL_VAL);
}

static bool system_writeString(GoldcrestVM* vm, Value* args)
{
  if (vm->options.write) vm->options.write(args[1].as<ObjString>()->text());

  return result(args, args[1]);
}

// Creates either the Object or Class class in the core module with [name].
static ObjClass* defineClass(GoldcrestVM* vm, ObjModule* module,
                             std::string_view name)
{
  ObjString* nameString = ObjString::create(vm, name);
  Root nameRoot(vm, nameString);

  ObjClass* classObj = ObjClass::createRaw(vm, 0, nameString);
  module->define(name, Value(classObj));
  return classObj;
}

void goldcrestInitializeCore(GoldcrestVM* vm)
{
  ObjModule* coreModule = ObjModule::create(vm, nullptr);
  Root coreModuleRoot(vm, coreModule);

  // The core module's key is null in the module map.
  vm->modules->set(NULL_VAL, Value(coreModule));

  // Define the root Object class. This has to be done a little specially
  // because it has no superclass.
  vm->objectClass = defineClass(vm, coreModule, "Object");
  primitive(vm, vm->objectClass, "!", object_not);
  primitive(vm, vm->objectClass, "==(_)", object_eqeq);
  primitive(vm, vm->objectClass, "!=(_)", object_bangeq);
  primitive(vm, vm->objectClass, "is(_)", object_is);
  primitive(vm, vm->objectClass, "toString", object_toString);
  primitive(vm, vm->objectClass, "type", object_type);

  // Now we can define Class, which is a subclass of Object.
  vm->classClass = defineClass(vm, coreModule, "Class");
  vm->classClass->bindSuperclass(vm->objectClass);
  primitive(vm, vm->classClass, "name", class_name);
  primitive(vm, vm->classClass, "supertype", class_supertype);
  primitive(vm, vm->classClass, "toString", class_toString);
  primitive(vm, vm->classClass, "attributes", class_attributes);

  // Finally, we can define Object's metaclass which is a subclass of Class.
  ObjClass* objectMetaclass = defineClass(vm, coreModule, "Object metaclass");

  // Wire up the metaclass relationships now that all three classes are built.
  vm->objectClass->classObj = objectMetaclass;
  objectMetaclass->classObj = vm->classClass;
  vm->classClass->classObj = vm->classClass;

  // Do this after wiring up the metaclasses so objectMetaclass doesn't get
  // collected.
  objectMetaclass->bindSuperclass(vm->classClass);

  primitive(vm, objectMetaclass, "same(_,_)", object_same);

  // The core class diagram ends up looking like this, where single lines point
  // to a class's superclass, and double lines point to its metaclass:
  //
  //        .------------------------------------. .====.
  //        |                  .---------------. | #    #
  //        v                  |               v | v    #
  //   .---------.   .-------------------.   .-------.  #
  //   | Object  |==>| Object metaclass  |==>| Class |=="
  //   '---------'   '-------------------'   '-------'
  //        ^                                 ^ ^ ^ ^
  //        |                  .--------------' # | #
  //        |                  |                # | #
  //   .---------.   .-------------------.      # | # -.
  //   |  Base   |==>|  Base metaclass   |======" | #  |
  //   '---------'   '-------------------'        | #  |
  //        ^                                     | #  |
  //        |                  .------------------' #  | Example classes
  //        |                  |                    #  |
  //   .---------.   .-------------------.          #  |
  //   | Derived |==>| Derived metaclass |=========="  |
  //   '---------'   '-------------------'            -'

  // The rest of the classes can now be defined normally.
  static_cast<void>(vm->interpret(NULL_VAL, coreModuleSource));

  vm->boolClass = coreModule->variable("Bool").as<ObjClass>();
  primitive(vm, vm->boolClass, "toString", bool_toString);
  primitive(vm, vm->boolClass, "!", bool_not);

  vm->fiberClass = coreModule->variable("Fiber").as<ObjClass>();
  primitive(vm, vm->fiberClass->classObj, "new(_)", fiber_new);
  primitive(vm, vm->fiberClass->classObj, "abort(_)", fiber_abort);
  primitive(vm, vm->fiberClass->classObj, "current", fiber_current);
  primitive(vm, vm->fiberClass->classObj, "suspend()", fiber_suspend);
  primitive(vm, vm->fiberClass->classObj, "yield()", fiber_yield);
  primitive(vm, vm->fiberClass->classObj, "yield(_)", fiber_yield1);
  primitive(vm, vm->fiberClass, "call()", fiber_call);
  primitive(vm, vm->fiberClass, "call(_)", fiber_call1);
  primitive(vm, vm->fiberClass, "error", fiber_error);
  primitive(vm, vm->fiberClass, "isDone", fiber_isDone);
  primitive(vm, vm->fiberClass, "transfer()", fiber_transfer);
  primitive(vm, vm->fiberClass, "transfer(_)", fiber_transfer1);
  primitive(vm, vm->fiberClass, "transferError(_)", fiber_transferError);
  primitive(vm, vm->fiberClass, "try()", fiber_try);
  primitive(vm, vm->fiberClass, "try(_)", fiber_try1);

  vm->fnClass = coreModule->variable("Fn").as<ObjClass>();
  primitive(vm, vm->fnClass->classObj, "new(_)", fn_new);

  primitive(vm, vm->fnClass, "arity", fn_arity);

  primitive(vm, vm->fnClass, "call()", fn_call<0>, MethodType::FunctionCall);
  primitive(vm, vm->fnClass, "call(_)", fn_call<1>, MethodType::FunctionCall);
  primitive(vm, vm->fnClass, "call(_,_)", fn_call<2>, MethodType::FunctionCall);
  primitive(vm, vm->fnClass, "call(_,_,_)", fn_call<3>, MethodType::FunctionCall);
  primitive(vm, vm->fnClass, "call(_,_,_,_)", fn_call<4>, MethodType::FunctionCall);
  primitive(vm, vm->fnClass, "call(_,_,_,_,_)", fn_call<5>, MethodType::FunctionCall);
  primitive(vm, vm->fnClass, "call(_,_,_,_,_,_)", fn_call<6>, MethodType::FunctionCall);
  primitive(vm, vm->fnClass, "call(_,_,_,_,_,_,_)", fn_call<7>, MethodType::FunctionCall);
  primitive(vm, vm->fnClass, "call(_,_,_,_,_,_,_,_)", fn_call<8>, MethodType::FunctionCall);
  primitive(vm, vm->fnClass, "call(_,_,_,_,_,_,_,_,_)", fn_call<9>, MethodType::FunctionCall);
  primitive(vm, vm->fnClass, "call(_,_,_,_,_,_,_,_,_,_)", fn_call<10>, MethodType::FunctionCall);
  primitive(vm, vm->fnClass, "call(_,_,_,_,_,_,_,_,_,_,_)", fn_call<11>, MethodType::FunctionCall);
  primitive(vm, vm->fnClass, "call(_,_,_,_,_,_,_,_,_,_,_,_)", fn_call<12>, MethodType::FunctionCall);
  primitive(vm, vm->fnClass, "call(_,_,_,_,_,_,_,_,_,_,_,_,_)", fn_call<13>, MethodType::FunctionCall);
  primitive(vm, vm->fnClass, "call(_,_,_,_,_,_,_,_,_,_,_,_,_,_)", fn_call<14>, MethodType::FunctionCall);
  primitive(vm, vm->fnClass, "call(_,_,_,_,_,_,_,_,_,_,_,_,_,_,_)", fn_call<15>, MethodType::FunctionCall);
  primitive(vm, vm->fnClass, "call(_,_,_,_,_,_,_,_,_,_,_,_,_,_,_,_)", fn_call<16>, MethodType::FunctionCall);

  primitive(vm, vm->fnClass, "toString", fn_toString);

  vm->nullClass = coreModule->variable("Null").as<ObjClass>();
  primitive(vm, vm->nullClass, "!", null_not);
  primitive(vm, vm->nullClass, "toString", null_toString);

  vm->numClass = coreModule->variable("Num").as<ObjClass>();
  primitive(vm, vm->numClass->classObj, "fromString(_)", num_fromString);
  primitive(vm, vm->numClass->classObj, "infinity",
            num_constant<[] { return std::numeric_limits<double>::infinity(); }>);
  primitive(vm, vm->numClass->classObj, "nan",
            num_constant<[] { return std::numeric_limits<double>::quiet_NaN(); }>);
  primitive(vm, vm->numClass->classObj, "pi",
            num_constant<[] { return std::numbers::pi; }>);
  primitive(vm, vm->numClass->classObj, "tau",
            num_constant<[] { return 2 * std::numbers::pi; }>);
  primitive(vm, vm->numClass->classObj, "largest",
            num_constant<[] { return std::numeric_limits<double>::max(); }>);
  primitive(vm, vm->numClass->classObj, "smallest",
            num_constant<[] { return std::numeric_limits<double>::min(); }>);
  primitive(vm, vm->numClass->classObj, "maxSafeInteger",
            num_constant<[] { return 9007199254740991.0; }>);
  primitive(vm, vm->numClass->classObj, "minSafeInteger",
            num_constant<[] { return -9007199254740991.0; }>);
  primitive(vm, vm->numClass, "-(_)",
            num_infix<[](double a, double b) { return a - b; }>);
  primitive(vm, vm->numClass, "+(_)",
            num_infix<[](double a, double b) { return a + b; }>);
  primitive(vm, vm->numClass, "*(_)",
            num_infix<[](double a, double b) { return a * b; }>);
  primitive(vm, vm->numClass, "/(_)",
            num_infix<[](double a, double b) { return a / b; }>);
  primitive(vm, vm->numClass, "<(_)",
            num_infix<[](double a, double b) { return a < b; }>);
  primitive(vm, vm->numClass, ">(_)",
            num_infix<[](double a, double b) { return (a > b); }>);
  primitive(vm, vm->numClass, "<=(_)",
            num_infix<[](double a, double b) { return a <= b; }>);
  primitive(vm, vm->numClass, ">=(_)",
            num_infix<[](double a, double b) { return a >= b; }>);
  primitive(vm, vm->numClass, "&(_)",
            num_bitwise<[](uint32_t a, uint32_t b) { return a & b; }>);
  primitive(vm, vm->numClass, "|(_)",
            num_bitwise<[](uint32_t a, uint32_t b) { return a | b; }>);
  primitive(vm, vm->numClass, "^(_)",
            num_bitwise<[](uint32_t a, uint32_t b) { return a ^ b; }>);
  primitive(vm, vm->numClass, "<<(_)",
            num_bitwise<[](uint32_t a, uint32_t b) { return a << (b & 31); }>);
  primitive(vm, vm->numClass, ">>(_)",
            num_bitwise<[](uint32_t a, uint32_t b) { return (a >> (b & 31)); }>);
  primitive(vm, vm->numClass, "abs",
            num_unary<[](double x) { return std::abs(x); }>);
  primitive(vm, vm->numClass, "acos",
            num_unary<[](double x) { return std::acos(x); }>);
  primitive(vm, vm->numClass, "asin",
            num_unary<[](double x) { return std::asin(x); }>);
  primitive(vm, vm->numClass, "atan",
            num_unary<[](double x) { return std::atan(x); }>);
  primitive(vm, vm->numClass, "cbrt",
            num_unary<[](double x) { return std::cbrt(x); }>);
  primitive(vm, vm->numClass, "ceil",
            num_unary<[](double x) { return std::ceil(x); }>);
  primitive(vm, vm->numClass, "cos",
            num_unary<[](double x) { return std::cos(x); }>);
  primitive(vm, vm->numClass, "floor",
            num_unary<[](double x) { return std::floor(x); }>);
  primitive(vm, vm->numClass, "-",
            num_unary<[](double x) { return -x; }>);
  primitive(vm, vm->numClass, "round",
            num_unary<[](double x) { return std::round(x); }>);
  primitive(vm, vm->numClass, "min(_)", num_min);
  primitive(vm, vm->numClass, "max(_)", num_max);
  primitive(vm, vm->numClass, "clamp(_,_)", num_clamp);
  primitive(vm, vm->numClass, "sin",
            num_unary<[](double x) { return std::sin(x); }>);
  primitive(vm, vm->numClass, "sqrt",
            num_unary<[](double x) { return std::sqrt(x); }>);
  primitive(vm, vm->numClass, "tan",
            num_unary<[](double x) { return std::tan(x); }>);
  primitive(vm, vm->numClass, "log",
            num_unary<[](double x) { return std::log(x); }>);
  primitive(vm, vm->numClass, "log2",
            num_unary<[](double x) { return std::log2(x); }>);
  primitive(vm, vm->numClass, "exp",
            num_unary<[](double x) { return std::exp(x); }>);
  primitive(vm, vm->numClass, "%(_)",
            num_infix<[](double a, double b) { return std::fmod(a, b); }>);
  primitive(vm, vm->numClass, "~",
            num_unary<[](double x) { return ~toBits(x); }>);
  primitive(vm, vm->numClass, "..(_)", num_dotDot);
  primitive(vm, vm->numClass, "...(_)", num_dotDotDot);
  primitive(vm, vm->numClass, "atan(_)", num_atan2);
  primitive(vm, vm->numClass, "pow(_)", num_pow);
  primitive(vm, vm->numClass, "fraction", num_fraction);
  primitive(vm, vm->numClass, "isInfinity",
            num_unary<[](double x) { return std::isinf(x); }>);
  primitive(vm, vm->numClass, "isInteger", num_isInteger);
  primitive(vm, vm->numClass, "isNan",
            num_unary<[](double x) { return std::isnan(x); }>);
  primitive(vm, vm->numClass, "sign", num_sign);
  primitive(vm, vm->numClass, "toString", num_toString);
  primitive(vm, vm->numClass, "format(_)", num_format);
  primitive(vm, vm->numClass, "truncate",
            num_unary<[](double x) { return std::trunc(x); }>);

  // These are defined just so that 0 and -0 are equal, which is specified by
  // IEEE 754 even though they have different bit representations.
  primitive(vm, vm->numClass, "==(_)", num_eqeq);
  primitive(vm, vm->numClass, "!=(_)", num_bangeq);

  vm->stringClass = coreModule->variable("String").as<ObjClass>();
  primitive(vm, vm->stringClass->classObj, "fromCodePoint(_)", string_fromCodePoint);
  primitive(vm, vm->stringClass->classObj, "fromByte(_)", string_fromByte);
  primitive(vm, vm->stringClass, "+(_)", string_plus);
  primitive(vm, vm->stringClass, "[_]", string_subscript);
  primitive(vm, vm->stringClass, "byteAt_(_)", string_byteAt);
  primitive(vm, vm->stringClass, "byteCount_", string_byteCount);
  primitive(vm, vm->stringClass, "codePointAt_(_)", string_codePointAt);
  primitive(vm, vm->stringClass, "contains(_)", string_contains);
  primitive(vm, vm->stringClass, "endsWith(_)", string_endsWith);
  primitive(vm, vm->stringClass, "indexOf(_)", string_indexOf1);
  primitive(vm, vm->stringClass, "indexOf(_,_)", string_indexOf2);
  primitive(vm, vm->stringClass, "iterate(_)", string_iterate);
  primitive(vm, vm->stringClass, "iterateByte_(_)", string_iterateByte);
  primitive(vm, vm->stringClass, "iteratorValue(_)", string_iteratorValue);
  primitive(vm, vm->stringClass, "startsWith(_)", string_startsWith);
  primitive(vm, vm->stringClass, "toString", string_toString);
  primitive(vm, vm->stringClass, "format(_)", string_format);

  vm->listClass = coreModule->variable("List").as<ObjClass>();
  primitive(vm, vm->listClass->classObj, "filled(_,_)", list_filled);
  primitive(vm, vm->listClass->classObj, "new()", list_new);
  primitive(vm, vm->listClass, "[_]", list_subscript);
  primitive(vm, vm->listClass, "[_]=(_)", list_subscriptSetter);
  primitive(vm, vm->listClass, "add(_)", list_add);
  primitive(vm, vm->listClass, "addCore_(_)", list_addCore);
  primitive(vm, vm->listClass, "clear()", list_clear);
  primitive(vm, vm->listClass, "count", list_count);
  primitive(vm, vm->listClass, "insert(_,_)", list_insert);
  primitive(vm, vm->listClass, "iterate(_)", list_iterate);
  primitive(vm, vm->listClass, "iteratorValue(_)", list_iteratorValue);
  primitive(vm, vm->listClass, "removeAt(_)", list_removeAt);
  primitive(vm, vm->listClass, "remove(_)", list_removeValue);
  primitive(vm, vm->listClass, "containsValue_(_)", list_containsValue);
  primitive(vm, vm->listClass, "indexOf(_)", list_indexOf);
  primitive(vm, vm->listClass, "joinStrings_(_)", list_joinStrings);
  primitive(vm, vm->listClass, "swap(_,_)", list_swap);

  vm->mapClass = coreModule->variable("Map").as<ObjClass>();
  primitive(vm, vm->mapClass->classObj, "new()", map_new);
  primitive(vm, vm->mapClass, "[_]", map_subscript);
  primitive(vm, vm->mapClass, "[_]=(_)", map_subscriptSetter);
  primitive(vm, vm->mapClass, "addCore_(_,_)", map_addCore);
  primitive(vm, vm->mapClass, "clear()", map_clear);
  primitive(vm, vm->mapClass, "containsKey(_)", map_containsKey);
  primitive(vm, vm->mapClass, "count", map_count);
  primitive(vm, vm->mapClass, "remove(_)", map_remove);
  primitive(vm, vm->mapClass, "iterate(_)", map_iterate);
  primitive(vm, vm->mapClass, "keyIteratorValue_(_)", map_keyIteratorValue);
  primitive(vm, vm->mapClass, "valueIteratorValue_(_)", map_valueIteratorValue);

  vm->rangeClass = coreModule->variable("Range").as<ObjClass>();
  primitive(vm, vm->rangeClass, "from", range_from);
  primitive(vm, vm->rangeClass, "to", range_to);
  primitive(vm, vm->rangeClass, "min", range_min);
  primitive(vm, vm->rangeClass, "max", range_max);
  primitive(vm, vm->rangeClass, "isInclusive", range_isInclusive);
  primitive(vm, vm->rangeClass, "iterate(_)", range_iterate);
  primitive(vm, vm->rangeClass, "iteratorValue(_)", range_iteratorValue);
  primitive(vm, vm->rangeClass, "toString", range_toString);

  ObjClass* systemClass = coreModule->variable("System").as<ObjClass>();
  primitive(vm, systemClass->classObj, "clock", system_clock);
  primitive(vm, systemClass->classObj, "gc()", system_gc);
  primitive(vm, systemClass->classObj, "writeString_(_)", system_writeString);

  // While bootstrapping the core types and running the core module, a number
  // of string objects have been created, many of which were instantiated
  // before stringClass was stored in the VM. Some of them *must* be created
  // first -- the ObjClass for string itself has a reference to the ObjString
  // for its name.
  //
  // These all currently have a nullptr classObj pointer, so go back and assign
  // them now that the string class is known.
  vm->heap.forEach([vm](Obj* obj)
  {
    if (obj->type == ObjType::String) obj->classObj = vm->stringClass;
  });
}
