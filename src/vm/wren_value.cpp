#include <algorithm>
#include <bit>
#include <cmath>
#include <cstdio>
#include <cstring>

#include "wren.hpp"
#include "wren_value.h"
#include "wren_vm.h"

#if WREN_DEBUG_TRACE_MEMORY
  #include "wren_debug.h"
#endif

// TODO: Tune these.
// The number of entries a map has room for at first, and the most it has
// without a hash table.
static constexpr uint32_t SMALL_MAP_ROOM = 8;

// The rate at which a collection's capacity grows when the size exceeds the
// current capacity. The new capacity will be determined by *multiplying* the
// old capacity by this. Growing geometrically is necessary to ensure that
// adding to a collection has O(1) amortized complexity.
static constexpr int GROW_FACTOR = 2;

// The number of call frames initially allocated when a fiber is created. Making
// this smaller makes fibers use less memory (at first) but spends more time
// reallocating when the call stack grows.
static constexpr int INITIAL_CALL_FRAMES = 4;

// Creates an object of the type [T] and the class [classObj] from [args], with
// [extraBytes] for the array at its end, and lets the garbage collector know it.
//
// What [args] refer to has to be safe from a collection.
template <typename T, typename... Args>
static T* newObj(WrenVM* vm, ObjClass* classObj, size_t extraBytes,
                 Args&&... args)
{
  const size_t size = sizeof(T) + extraBytes;
  wrenCountBytes(vm, size);
  void* memory = vm->heap.allocate(size);
  T* object = new (memory) T(std::forward<Args>(args)...);
  object->classObj = classObj;
  return object;
}

// Calls [function] with [obj] as the type it is of.
template <typename Function>
static void visit(Obj* obj, Function function)
{
  switch (obj->type)
  {
    case ObjType::None:     UNREACHABLE(); break;
    case ObjType::Class:    function(static_cast<ObjClass*>(obj)); break;
    case ObjType::Closure:  function(static_cast<ObjClosure*>(obj)); break;
    case ObjType::Fiber:    function(static_cast<ObjFiber*>(obj)); break;
    case ObjType::Fn:       function(static_cast<ObjFn*>(obj)); break;
    case ObjType::Foreign:  function(static_cast<ObjForeign*>(obj)); break;
    case ObjType::Instance: function(static_cast<ObjInstance*>(obj)); break;
    case ObjType::List:     function(static_cast<ObjList*>(obj)); break;
    case ObjType::Map:      function(static_cast<ObjMap*>(obj)); break;
    case ObjType::Module:   function(static_cast<ObjModule*>(obj)); break;
    case ObjType::Range:    function(static_cast<ObjRange*>(obj)); break;
    case ObjType::String:   function(static_cast<ObjString*>(obj)); break;
    case ObjType::Upvalue:  function(static_cast<ObjUpvalue*>(obj)); break;
  }
}

ObjClass* wrenNewSingleClass(WrenVM* vm, int numFields, ObjString* name)
{
  return newObj<ObjClass>(vm, nullptr, 0, vm, numFields, name);
}

void wrenBindSuperclass(ObjClass* subclass, ObjClass* superclass)
{
  ASSERT(superclass != nullptr, "Must have superclass.");

  subclass->superclass = superclass;

  // Include the superclass in the total number of fields.
  if (subclass->numFields != -1)
  {
    subclass->numFields += superclass->numFields;
  }
  else
  {
    ASSERT(superclass->numFields == 0,
           "A foreign class cannot inherit from a class with fields.");
  }

  // Inherit methods from its superclass.
  for (int i = 0; i < superclass->methods.count; i++)
  {
    wrenBindMethod(subclass, i, superclass->methods[i]);
  }
}

ObjClass* wrenNewClass(WrenVM* vm, ObjClass* superclass, int numFields,
                       ObjString* name)
{
  // Nothing else may hold the superclass: it can be what a call returned.
  Root superclassRoot(vm, superclass);

  // Create the metaclass.
  Value metaclassName = wrenStringFormat(vm, "{} metaclass", name);
  Root metaclassNameRoot(vm, metaclassName);

  ObjClass* metaclass = wrenNewSingleClass(vm, 0,
                                           metaclassName.as<ObjString>());
  metaclass->classObj = vm->classClass;

  // Make sure the metaclass isn't collected when we allocate the class.
  Root metaclassRoot(vm, metaclass);

  // Metaclasses always inherit Class and do not parallel the non-metaclass
  // hierarchy.
  wrenBindSuperclass(metaclass, vm->classClass);

  ObjClass* classObj = wrenNewSingleClass(vm, numFields, name);

  // Make sure the class isn't collected while the inherited methods are being
  // bound.
  Root classRoot(vm, classObj);

  classObj->classObj = metaclass;
  wrenBindSuperclass(classObj, superclass);

  return classObj;
}

void wrenBindMethod(ObjClass* classObj, int symbol, Method method)
{
  MethodBuffer& methods = classObj->methods;

  // Make sure the buffer is big enough to contain the symbol's index.
  if (symbol >= methods.count)
  {
    methods.fill(Method(), symbol - methods.count + 1);
  }

  methods[symbol] = method;
}

ObjClosure* wrenNewClosure(WrenVM* vm, ObjFn* fn)
{
  ObjClosure* closure = newObj<ObjClosure>(
      vm, vm->fnClass, sizeof(ObjUpvalue*) * fn->numUpvalues, fn);

  // Clear the upvalue array. We need to do this in case a GC is triggered
  // after the closure is created but before the upvalue array is populated.
  for (int i = 0; i < fn->numUpvalues; i++) closure->upvalues[i] = nullptr;

  return closure;
}

ObjFiber* wrenNewFiber(WrenVM* vm, ObjClosure* closure)
{
  // Allocate the arrays before the fiber in case it triggers a GC.
  auto frames = makeVmArray<CallFrame>(vm, INITIAL_CALL_FRAMES);

  // Add one slot for the unused implicit receiver slot that the compiler
  // assumes all functions have.
  int stackCapacity = closure == nullptr
      ? 1
      : wrenPowerOf2Ceil(closure->fn->maxSlots + 1);
  auto stack = makeVmArray<Value>(vm, stackCapacity);

  ObjFiber* fiber = newObj<ObjFiber>(vm, vm->fiberClass, 0, std::move(stack),
                                     stackCapacity, std::move(frames),
                                     INITIAL_CALL_FRAMES);

  if (closure != nullptr)
  {
    // Initialize the first call frame.
    wrenAppendCallFrame(fiber, closure, fiber->stack.get());

    // The first slot always holds the closure.
    *fiber->stackTop++ = Value(closure);
  }

  return fiber;
}

void wrenEnsureStack(WrenVM* vm, ObjFiber* fiber, int needed)
{
  if (fiber->stackCapacity >= needed) return;

  int capacity = wrenPowerOf2Ceil(needed);

  Value* oldStack = fiber->stack.get();
  resizeVmArray(fiber->stack, fiber->stackCapacity, capacity);
  fiber->stackCapacity = capacity;

  // If the reallocation moves the stack, then we need to recalculate every
  // pointer that points into the old stack to into the same relative distance
  // in the new stack. We have to be a little careful about how these are
  // calculated because pointer subtraction is only well-defined within a
  // single array, hence the slightly redundant-looking arithmetic below.
  Value* stack = fiber->stack.get();
  if (stack != oldStack)
  {
    // Top of the stack.
    if (vm->apiStack >= oldStack && vm->apiStack <= fiber->stackTop)
    {
      vm->apiStack = stack + (vm->apiStack - oldStack);
    }

    // Stack pointer for each call frame.
    for (int i = 0; i < fiber->numFrames; i++)
    {
      CallFrame& frame = fiber->frames[i];
      frame.stackStart = stack + (frame.stackStart - oldStack);
    }

    // Open upvalues.
    for (ObjUpvalue* upvalue = fiber->openUpvalues;
         upvalue != nullptr;
         upvalue = upvalue->nextOpen)
    {
      upvalue->value = stack + (upvalue->value - oldStack);
    }

    fiber->stackTop = stack + (fiber->stackTop - oldStack);
  }
}

ObjForeign* wrenNewForeign(WrenVM* vm, ObjClass* classObj, size_t size)
{
  ObjForeign* object = newObj<ObjForeign>(vm, classObj, size,
                                          classObj->foreign.finalize);

  // Zero out the bytes.
  memset(object->data, 0, size);
  return object;
}

ObjFn* wrenNewFunction(WrenVM* vm, ObjModule* module, int maxSlots)
{
  auto debug = makeVmPtr<FnDebug>(vm, vm);
  return newObj<ObjFn>(vm, vm->fnClass, 0, vm, module, maxSlots,
                       std::move(debug));
}

void wrenFunctionBindName(WrenVM* vm, ObjFn* fn, std::string_view name)
{
  auto copy = makeVmArray<char>(vm, name.size() + 1);
  name.copy(copy.get(), name.size());
  copy[name.size()] = '\0';
  fn->debug->name = std::move(copy);
}

Value wrenNewInstance(WrenVM* vm, ObjClass* classObj)
{
  ObjInstance* instance = newObj<ObjInstance>(
      vm, classObj, sizeof(Value) * classObj->numFields);

  // Initialize fields to null.
  for (int i = 0; i < classObj->numFields; i++)
  {
    instance->fields[i] = NULL_VAL;
  }

  return Value(instance);
}

ObjList* wrenNewList(WrenVM* vm, uint32_t numElements)
{
  ObjList* list = newObj<ObjList>(vm, vm->listClass, 0, vm);
  if (numElements > 0)
  {
    // Make the room before the elements count, in case it triggers a GC.
    Root listRoot(vm, list);
    list->elements.setCapacity(numElements);
    list->elements.count = numElements;
  }

  return list;
}

void wrenListInsert(WrenVM* vm, ObjList* list, Value value, uint32_t index)
{
  Root valueRoot(vm, value);

  // Add a slot at the end of the list.
  list->elements.write(NULL_VAL);

  // Shift the existing elements down.
  for (uint32_t i = list->elements.count - 1; i > index; i--)
  {
    list->elements[i] = list->elements[i - 1];
  }

  // Store the new element.
  list->elements[index] = value;
}

int wrenListIndexOf(const ObjList* list, Value value)
{
  for (int i = 0; i < list->elements.count; i++)
  {
    if (wrenValuesEqual(list->elements[i], value)) return i;
  }

  return -1;
}

Value wrenListRemoveAt(WrenVM* vm, ObjList* list, uint32_t index)
{
  Value removed = list->elements[index];

  Root removedRoot(vm, removed);

  // Shift items up.
  for (int i = index; i < list->elements.count - 1; i++)
  {
    list->elements[i] = list->elements[i + 1];
  }

  // If we have too much excess capacity, shrink it.
  if (list->elements.capacity / GROW_FACTOR >= list->elements.count)
  {
    list->elements.setCapacity(list->elements.capacity / GROW_FACTOR);
  }

  list->elements.count--;
  return removed;
}

ObjMap* wrenNewMap(WrenVM* vm)
{
  return newObj<ObjMap>(vm, vm->mapClass, 0, vm);
}

static uint32_t hashBits(uint64_t hash)
{
  // From v8's ComputeLongHash() which in turn cites:
  // Thomas Wang, Integer Hash Functions.
  // http://www.concentric.net/~Ttwang/tech/inthash.htm
  hash = ~hash + (hash << 18);  // hash = (hash << 18) - hash - 1;
  hash = hash ^ (hash >> 31);
  hash = hash * 21;  // hash = (hash + (hash << 2)) + (hash << 4);
  hash = hash ^ (hash >> 11);
  hash = hash + (hash << 6);
  hash = hash ^ (hash >> 22);
  return static_cast<uint32_t>(hash & 0x3fffffff);
}

// Generates a hash code for [num].
static uint32_t hashNumber(double num)
{
  // An integer is nearly its own hash code. Numbers in a row, which are the most
  // common keys, get slots in a row: there are no collisions, and memory is read
  // in order. See Probe for numbers that are less convenient.
  if (num >= INT32_MIN && num <= INT32_MAX)
  {
    const int32_t integer = static_cast<int32_t>(num);
    if (integer == num)
    {
      const uint32_t bits = static_cast<uint32_t>(integer);
      return bits ^ (bits >> 16);
    }
  }

  // Hash the raw bits of the value.
  return hashBits(std::bit_cast<uint64_t>(num));
}

// Generates a hash code for [a] and [b] together.
static uint32_t hashPair(double a, double b)
{
  return hashNumber(a) * 0x9e3779b1 + hashNumber(b);
}

// Generates a hash code for [object].
static uint32_t hashObject(Obj* object)
{
  switch (object->type)
  {
    case ObjType::Class:
      // Classes just use their name.
      return hashObject(static_cast<ObjClass*>(object)->name);

      // Allow bare (non-closure) functions so that we can use a map to find
      // existing constants in a function's constant table. This is only used
      // internally. Since user code never sees a non-closure function, they
      // cannot use them as map keys.
    case ObjType::Fn:
    {
      ObjFn* fn = static_cast<ObjFn*>(object);
      return hashPair(fn->arity, fn->code.count);
    }

    case ObjType::Range:
    {
      ObjRange* range = static_cast<ObjRange*>(object);
      return hashPair(range->from, range->to);
    }

    case ObjType::String:
      return static_cast<ObjString*>(object)->hash;

    default:
      ASSERT(false, "Only immutable objects can be hashed.");
      return 0;
  }
}

// Generates a hash code for [value], which must be one of the built-in
// immutable types: null, bool, class, num, range, or string.
static uint32_t hashValue(Value value)
{
  // TODO: We'll probably want to randomize this at some point.
  if (value.isObj()) return hashObject(value.asObj());
  return value.isNum() ? hashNumber(value.asNum()) : hashBits(value.bits());
}

// The slots to look for a key in, one after another.
//
// The next ones depend on all of the hash code and not only on the bits that the
// first one is made of, so keys that begin at the same slot part soon. When the
// bits are used up, what is left goes through every slot there is.
class Probe
{
public:
  Probe(uint32_t hash, uint32_t numSlots)
    : slot_(hash), rest_(hash), mask_(numSlots - 1) {}

  uint32_t slot() const { return slot_ & mask_; }

  void next()
  {
    rest_ >>= 5;
    slot_ = slot_ * 5 + rest_ + 1;
  }

private:
  uint32_t slot_;
  uint32_t rest_;
  uint32_t mask_;
};

// The index of the entry of [key] in [map], or NO_ENTRY. When the map has a hash
// table, [slot] becomes the key's slot: the one with that entry, or the empty
// one where it belongs.
static uint32_t findEntry(const ObjMap* map, Value key, uint32_t* slot)
{
  // The key of a removed entry is equal to none.
  if (map->numSlots == 0)
  {
    for (uint32_t i = map->first; i < map->used; i++)
    {
      if (wrenValuesEqual(map->entries[i].key, key)) return i;
    }

    return ObjMap::NO_ENTRY;
  }

  // There always is an empty slot to stop at: the entries have less room than
  // there are slots.
  Probe probe(hashValue(key), map->numSlots);
  uint32_t index;
  while ((index = map->slots[probe.slot()]) != ObjMap::NO_ENTRY &&
         !wrenValuesEqual(map->entries[index].key, key))
  {
    probe.next();
  }

  *slot = probe.slot();
  return index;
}

// Makes the arrays of [map] anew, without the entries that were removed and
// with room for about twice as many as are left.
static void rebuildMap(WrenVM* vm, ObjMap* map)
{
  uint32_t room = SMALL_MAP_ROOM;
  uint32_t numSlots = 0;
  if (map->count * GROW_FACTOR > room)
  {
    // Three quarters of the slots get an entry at most. Fewer would take more
    // memory, but reduce collisions which makes lookup faster.
    numSlots = std::bit_ceil(map->count * GROW_FACTOR / 3 * 4);
    room = numSlots / 4 * 3;
  }

  auto entries = makeVmArray<MapEntry>(vm, room);
  VmArray<uint32_t> slots(nullptr, {vm});
  if (numSlots > 0)
  {
    slots = makeVmArray<uint32_t>(vm, numSlots);
    std::fill_n(slots.get(), numSlots, ObjMap::NO_ENTRY);
  }

  uint32_t used = 0;
  for (uint32_t i = map->first; i < map->used; i++)
  {
    const MapEntry& entry = map->entries[i];
    if (entry.key.isUndefined()) continue;

    if (numSlots > 0)
    {
      // The keys are all different, so any empty slot will do.
      Probe probe(hashValue(entry.key), numSlots);
      while (slots[probe.slot()] != ObjMap::NO_ENTRY) probe.next();
      slots[probe.slot()] = used;
    }

    entries[used++] = entry;
  }

  map->entries = std::move(entries);
  map->slots = std::move(slots);
  map->room = room;
  map->numSlots = numSlots;
  map->used = used;
  map->first = 0;
}

Value wrenMapGet(const ObjMap* map, Value key)
{
  uint32_t slot = 0;
  const uint32_t index = findEntry(map, key, &slot);
  return index != ObjMap::NO_ENTRY ? map->entries[index].value : UNDEFINED_VAL;
}

void wrenMapSet(WrenVM* vm, ObjMap* map, Value key, Value value)
{
  uint32_t slot = 0;
  const uint32_t index = findEntry(map, key, &slot);
  if (index != ObjMap::NO_ENTRY)
  {
    // Already present, so just replace the value.
    map->entries[index].value = value;
    return;
  }

  // Make room first if there is none, or if there is far too much of it.
  if (map->used == map->room ||
      (map->numSlots > 0 && map->count < map->room / 8))
  {
    rebuildMap(vm, map);
    findEntry(map, key, &slot);
  }

  if (map->numSlots > 0) map->slots[slot] = map->used;
  map->entries[map->used++] = {key, value};
  map->count++;
}

void wrenMapClear(ObjMap* map)
{
  map->entries.reset();
  map->slots.reset();
  map->room = 0;
  map->numSlots = 0;
  map->count = 0;
  map->used = 0;
  map->first = 0;
}

Value wrenMapRemoveKey(ObjMap* map, Value key)
{
  uint32_t slot = 0;
  const uint32_t index = findEntry(map, key, &slot);
  if (index == ObjMap::NO_ENTRY) return NULL_VAL;

  const Value value = map->entries[index].value;
  map->entries[index] = {UNDEFINED_VAL, NULL_VAL};
  map->count--;

  if (map->count == 0)
  {
    // Removed the last item, so free the arrays.
    wrenMapClear(map);
    return value;
  }

  // A map that is emptied from its beginning, as a queue is, would otherwise be
  // slower and slower to iterate over.
  while (map->entries[map->first].key.isUndefined()) map->first++;

  return value;
}

ObjModule* wrenNewModule(WrenVM* vm, ObjString* name)
{
  // Modules are never used as first-class objects, so don't need a class.
  return newObj<ObjModule>(vm, nullptr, 0, vm, name);
}

Value wrenNewRange(WrenVM* vm, double from, double to, bool isInclusive)
{
  return Value(newObj<ObjRange>(vm, vm->rangeClass, 0, from, to, isInclusive));
}

// Creates a new string object with a null-terminated buffer large enough to
// hold a string of [length] but does not fill in the bytes.
//
// The caller is expected to fill in the buffer and then calculate the string's
// hash.
static ObjString* allocateString(WrenVM* vm, size_t length)
{
  ObjString* string = newObj<ObjString>(vm, vm->stringClass, length + 1,
                                        static_cast<uint32_t>(length));
  string->value[length] = '\0';
  return string;
}

uint32_t wrenHashText(std::string_view text)
{
  // FNV-1a hash. See: http://www.isthe.com/chongo/tech/comp/fnv/
  uint32_t hash = 2166136261u;
  for (char c : text)
  {
    hash ^= c;
    hash *= 16777619;
  }

  return hash;
}

// Calculates and stores the hash code for [string].
//
// This is O(n) on the length of the string, but we only call this when a new
// string is created. Since the creation is also O(n) (to copy/initialize all
// the bytes), we allow this here.
static void hashString(ObjString* string)
{
  string->hash = wrenHashText(string->text());
}

Value wrenNewString(WrenVM* vm, std::string_view text)
{
  return wrenConcatenate(vm, {text});
}

Value wrenConcatenate(WrenVM* vm,
                      std::initializer_list<std::string_view> parts)
{
  size_t length = 0;
  for (std::string_view part : parts) length += part.size();

  ObjString* string = allocateString(vm, length);

  char* end = string->value;
  for (std::string_view part : parts) end += part.copy(end, part.size());

  hashString(string);
  return Value(string);
}

Value wrenJoinStrings(WrenVM* vm, const ObjList* strings,
                      std::string_view separator)
{
  if (strings->elements.count == 0) return wrenNewString(vm, "");

  size_t length = separator.size() * (strings->elements.count - 1);
  for (Value string : strings->elements) length += string.as<ObjString>()->length;

  ObjString* joined = allocateString(vm, length);

  char* end = joined->value;
  for (int i = 0; i < strings->elements.count; i++)
  {
    if (i > 0) end += separator.copy(end, separator.size());

    const std::string_view string = strings->elements[i].as<ObjString>()->text();
    end += string.copy(end, string.size());
  }

  hashString(joined);
  return Value(joined);
}

Value wrenNewStringFromRange(WrenVM* vm, ObjString* source, int start,
                             uint32_t count, int step)
{
  uint8_t* from = source->bytes();
  int length = 0;
  for (uint32_t i = 0; i < count; i++)
  {
    length += wrenUtf8DecodeNumBytes(from[start + i * step]);
  }

  ObjString* result = allocateString(vm, length);

  uint8_t* to = result->bytes();
  for (uint32_t i = 0; i < count; i++)
  {
    int index = start + i * step;
    int codePoint = wrenUtf8Decode(from + index, source->length - index);

    if (codePoint != -1)
    {
      to += wrenUtf8Encode(codePoint, to);
    }
  }

  hashString(result);
  return Value(result);
}

Value wrenNumToString(WrenVM* vm, double value)
{
  // Edge case: If the value is NaN or infinity, different versions of libc
  // produce different outputs (some will format it signed and some won't). To
  // get reliable output, handle it ourselves.
  if (std::isnan(value)) return wrenNewString(vm, "nan");
  if (std::isinf(value))
  {
    return wrenNewString(vm, value > 0.0 ? "infinity" : "-infinity");
  }

  // This is large enough to hold any double converted to a string using
  // "%.14g". Example:
  //
  //     -1.12345678901234e-1022
  //
  // So we have:
  //
  // + 1 char for sign
  // + 1 char for digit
  // + 1 char for "."
  // + 14 chars for decimal digits
  // + 1 char for "e"
  // + 1 char for "-" or "+"
  // + 4 chars for exponent
  // + 1 char for "\0"
  // = 24
  char buffer[24];
  int length = snprintf(buffer, sizeof(buffer), "%.14g", value);
  return wrenNewString(vm, {buffer, static_cast<size_t>(length)});
}

Value wrenStringFromCodePoint(WrenVM* vm, int value)
{
  int length = wrenUtf8EncodeNumBytes(value);
  ASSERT(length != 0, "Value out of range.");

  ObjString* string = allocateString(vm, length);

  wrenUtf8Encode(value, string->bytes());
  hashString(string);

  return Value(string);
}

Value wrenStringFromByte(WrenVM *vm, uint8_t value)
{
  int length = 1;
  ObjString* string = allocateString(vm, length);
  string->value[0] = value;
  hashString(string);
  return Value(string);
}

Value wrenStringFormat(WrenVM* vm, std::string_view format,
                       std::initializer_list<FormatArg> args)
{
  // Calculate the length of the result string. Do this up front so we can
  // create the final string with a single allocation.
  size_t length = format.size() - args.size() * 2;
  for (const FormatArg& arg : args) length += arg.text.size();

  ObjString* string = allocateString(vm, length);

  char* end = string->value;
  for (const FormatArg& arg : args)
  {
    // Everything up to the "{}" is literal.
    size_t literal = format.find("{}");
    ASSERT(literal != std::string_view::npos, "More arguments than {}.");
    end += format.copy(end, literal);
    end += arg.text.copy(end, arg.text.size());
    format.remove_prefix(literal + 2);
  }
  format.copy(end, format.size());

  hashString(string);
  return Value(string);
}

Value wrenStringCodePointAt(WrenVM* vm, ObjString* string, uint32_t index)
{
  ASSERT(index < string->length, "Index out of bounds.");

  int codePoint = wrenUtf8Decode(string->bytes() + index,
                                 string->length - index);
  if (codePoint == -1)
  {
    // If it isn't a valid UTF-8 sequence, treat it as a single raw byte.
    return wrenNewString(vm, {string->value + index, 1});
  }

  return wrenStringFromCodePoint(vm, codePoint);
}

// Uses the Boyer-Moore-Horspool string matching algorithm.
uint32_t wrenStringFind(const ObjString* haystack, const ObjString* needle,
                        uint32_t start)
{
  // Edge case: An empty needle is always found.
  if (needle->length == 0) return start;

  // If the needle goes past the haystack it won't be found.
  if (start + needle->length > haystack->length) return UINT32_MAX;

  // If the startIndex is too far it also won't be found.
  if (start >= haystack->length) return UINT32_MAX;

  // Filling the table below takes longer than going through a short haystack.
  // And for a single character nothing is as fast as memchr(), which this is.
  if (needle->length == 1 || haystack->length - start < 256)
  {
    const size_t found = haystack->text().find(needle->text(), start);
    return found == std::string_view::npos ? UINT32_MAX
                                           : static_cast<uint32_t>(found);
  }

  // Pre-calculate the shift table. For each character (8-bit value), we
  // determine how far the search window can be advanced if that character is
  // the last character in the haystack where we are searching for the needle
  // and the needle doesn't match there.
  uint32_t shift[UINT8_MAX + 1];
  uint32_t needleEnd = needle->length - 1;

  // By default, we assume the character is not the needle at all. In that case
  // case, if a match fails on that character, we can advance one whole needle
  // width since.
  for (uint32_t& distance : shift) distance = needle->length;

  // Then, for every character in the needle, determine how far it is from the
  // end. If a match fails on that character, we can advance the window such
  // that it the last character in it lines up with the last place we could
  // find it in the needle.
  for (uint32_t index = 0; index < needleEnd; index++)
  {
    char c = needle->value[index];
    shift[static_cast<uint8_t>(c)] = needleEnd - index;
  }

  // Slide the needle across the haystack, looking for the first match or
  // stopping if the needle goes off the end.
  char lastChar = needle->value[needleEnd];
  uint32_t range = haystack->length - needle->length;

  for (uint32_t index = start; index <= range; )
  {
    // Compare the last character in the haystack's window to the last character
    // in the needle. If it matches, see if the whole needle matches.
    char c = haystack->value[index + needleEnd];
    if (lastChar == c &&
        memcmp(haystack->value + index, needle->value, needleEnd) == 0)
    {
      // Found a match.
      return index;
    }

    // Otherwise, slide the needle forward.
    index += shift[static_cast<uint8_t>(c)];
  }

  // Not found.
  return UINT32_MAX;
}

ObjUpvalue* wrenNewUpvalue(WrenVM* vm, ObjFiber* fiber, Value* value)
{
  // Upvalues are never used as first-class objects, so don't need a class.
  return newObj<ObjUpvalue>(vm, nullptr, 0, fiber, value);
}

void wrenGrayObj(WrenVM* vm, Obj* obj)
{
  if (obj == nullptr) return;

  // Stop if the object is already darkened so we don't get stuck in a cycle.
  if (obj->isDark) return;

  // It's been reached.
  obj->isDark = true;

  // Add it to the gray list so it can be recursively explored for
  // more marks later.
  if (vm->grayCount >= vm->grayCapacity)
  {
    vm->grayCapacity = vm->grayCount * 2;
    vm->gray = (Obj**)vm->config.reallocateFn(vm->gray,
                                              vm->grayCapacity * sizeof(Obj*),
                                              vm->config.userData);
  }

  vm->gray[vm->grayCount++] = obj;
}

void wrenGrayValue(WrenVM* vm, Value value)
{
  if (!value.isObj()) return;
  wrenGrayObj(vm, value.asObj());
}

void wrenGrayBuffer(WrenVM* vm, const ValueBuffer& buffer)
{
  for (Value value : buffer) wrenGrayValue(vm, value);
}

static void blacken(WrenVM* vm, ObjClass* classObj)
{
  // The metaclass.
  wrenGrayObj(vm, classObj->classObj);

  // The superclass.
  wrenGrayObj(vm, classObj->superclass);

  // Method function objects.
  for (const Method& method : classObj->methods)
  {
    if (method.type == MethodType::Block) wrenGrayObj(vm, method.as.closure);
  }

  wrenGrayObj(vm, classObj->name);

  wrenGrayValue(vm, classObj->attributes);

  // Keep track of how much memory is still in use.
  vm->bytesAllocated += sizeof(ObjClass);
  vm->bytesAllocated += classObj->methods.capacity * sizeof(Method);
}

static void blacken(WrenVM* vm, ObjClosure* closure)
{
  // Mark the function.
  wrenGrayObj(vm, closure->fn);

  // Mark the upvalues.
  for (int i = 0; i < closure->fn->numUpvalues; i++)
  {
    wrenGrayObj(vm, closure->upvalues[i]);
  }

  // Keep track of how much memory is still in use.
  vm->bytesAllocated += sizeof(ObjClosure);
  vm->bytesAllocated += sizeof(ObjUpvalue*) * closure->fn->numUpvalues;
}

static void blacken(WrenVM* vm, ObjFiber* fiber)
{
  // Stack functions.
  for (int i = 0; i < fiber->numFrames; i++)
  {
    wrenGrayObj(vm, fiber->frames[i].closure);
  }

  // Stack variables.
  for (Value* slot = fiber->stack.get(); slot < fiber->stackTop; slot++)
  {
    wrenGrayValue(vm, *slot);
  }

  // Open upvalues.
  ObjUpvalue* upvalue = fiber->openUpvalues;
  while (upvalue != nullptr)
  {
    wrenGrayObj(vm, upvalue);
    upvalue = upvalue->nextOpen;
  }

  // The caller.
  wrenGrayObj(vm, fiber->caller);
  wrenGrayValue(vm, fiber->error);

  // Keep track of how much memory is still in use.
  vm->bytesAllocated += sizeof(ObjFiber);
  vm->bytesAllocated += fiber->frameCapacity * sizeof(CallFrame);
  vm->bytesAllocated += fiber->stackCapacity * sizeof(Value);
}

static void blacken(WrenVM* vm, ObjFn* fn)
{
  // Mark the constants.
  wrenGrayBuffer(vm, fn->constants);

  // Mark the module it belongs to, in case it's been unloaded.
  wrenGrayObj(vm, fn->module);

  // Keep track of how much memory is still in use.
  vm->bytesAllocated += sizeof(ObjFn);
  vm->bytesAllocated += sizeof(uint8_t) * fn->code.capacity;
  vm->bytesAllocated += sizeof(Value) * fn->constants.capacity;

  // The debug line number buffer.
  vm->bytesAllocated += sizeof(int) * fn->code.capacity;
  // TODO: What about the function name?
}

static void blacken(WrenVM* vm, ObjForeign* foreign)
{
  // TODO: Keep track of how much memory the foreign object uses. We can store
  // this in each foreign object, but it will balloon the size. We may not want
  // that much overhead. One option would be to let the foreign class register
  // a C function that returns a size for the object. That way the VM doesn't
  // always have to explicitly store it.
}

static void blacken(WrenVM* vm, ObjInstance* instance)
{
  wrenGrayObj(vm, instance->classObj);

  // Mark the fields.
  for (int i = 0; i < instance->classObj->numFields; i++)
  {
    wrenGrayValue(vm, instance->fields[i]);
  }

  // Keep track of how much memory is still in use.
  vm->bytesAllocated += sizeof(ObjInstance);
  vm->bytesAllocated += sizeof(Value) * instance->classObj->numFields;
}

static void blacken(WrenVM* vm, ObjList* list)
{
  // Mark the elements.
  wrenGrayBuffer(vm, list->elements);

  // Keep track of how much memory is still in use.
  vm->bytesAllocated += sizeof(ObjList);
  vm->bytesAllocated += sizeof(Value) * list->elements.capacity;
}

static void blacken(WrenVM* vm, ObjMap* map)
{
  // Mark the entries.
  for (uint32_t i = map->first; i < map->used; i++)
  {
    const MapEntry& entry = map->entries[i];
    if (entry.key.isUndefined()) continue;

    wrenGrayValue(vm, entry.key);
    wrenGrayValue(vm, entry.value);
  }

  // Keep track of how much memory is still in use.
  vm->bytesAllocated += sizeof(ObjMap);
  vm->bytesAllocated += sizeof(MapEntry) * map->room;
  vm->bytesAllocated += sizeof(uint32_t) * map->numSlots;
}

static void blacken(WrenVM* vm, ObjModule* module)
{
  // Top-level variables.
  wrenGrayBuffer(vm, module->variables);

  wrenBlackenSymbolTable(vm, module->variableNames);

  wrenGrayObj(vm, module->name);

  // Keep track of how much memory is still in use.
  vm->bytesAllocated += sizeof(ObjModule);
}

static void blacken(WrenVM* vm, ObjRange* range)
{
  // Keep track of how much memory is still in use.
  vm->bytesAllocated += sizeof(ObjRange);
}

static void blacken(WrenVM* vm, ObjString* string)
{
  // Keep track of how much memory is still in use.
  vm->bytesAllocated += sizeof(ObjString) + string->length + 1;
}

static void blacken(WrenVM* vm, ObjUpvalue* upvalue)
{
  // Mark the closed-over object (in case it is closed), or else the fiber that
  // has it on its stack.
  wrenGrayValue(vm, upvalue->closed);
  wrenGrayObj(vm, upvalue->fiber);

  // Keep track of how much memory is still in use.
  vm->bytesAllocated += sizeof(ObjUpvalue);
}

static void blackenObject(WrenVM* vm, Obj* obj)
{
#if WREN_DEBUG_TRACE_MEMORY
  printf("mark ");
  wrenDumpValue(Value(obj));
  printf(" @ %p\n", obj);
#endif

  // Traverse the object's fields.
  visit(obj, [vm](auto* object) { blacken(vm, object); });
}

void wrenBlackenObjects(WrenVM* vm)
{
  while (vm->grayCount > 0)
  {
    // Pop an item from the gray stack.
    Obj* obj = vm->gray[--vm->grayCount];
    blackenObject(vm, obj);
  }
}

void wrenDestroyObj(WrenVM* vm, Obj* obj)
{
#if WREN_DEBUG_TRACE_MEMORY
  // Not its value: what it refers to may be gone.
  printf("free %p\n", static_cast<void*>(obj));
#endif

  if (obj->type == ObjType::Foreign)
  {
    ObjForeign* foreign = static_cast<ObjForeign*>(obj);
    if (foreign->finalize != nullptr) foreign->finalize(foreign->data);
  }

  visit(obj, [](auto* object) { std::destroy_at(object); });
}

ObjClass* wrenGetClass(WrenVM* vm, Value value)
{
  return wrenGetClassInline(vm, value);
}

bool wrenValuesEqual(Value a, Value b)
{
  if (a.isSame(b)) return true;

  // If we get here, it's only possible for two heap-allocated immutable objects
  // to be equal.
  if (!a.isObj() || !b.isObj()) return false;

  Obj* aObj = a.asObj();
  Obj* bObj = b.asObj();

  // Must be the same type.
  if (aObj->type != bObj->type) return false;

  switch (aObj->type)
  {
    case ObjType::Range:
    {
      ObjRange* aRange = static_cast<ObjRange*>(aObj);
      ObjRange* bRange = static_cast<ObjRange*>(bObj);
      return aRange->from == bRange->from &&
             aRange->to == bRange->to &&
             aRange->isInclusive == bRange->isInclusive;
    }

    case ObjType::String:
    {
      ObjString* aString = static_cast<ObjString*>(aObj);
      ObjString* bString = static_cast<ObjString*>(bObj);
      return aString->hash == bString->hash &&
             aString->text() == bString->text();
    }

    default:
      // All other types are only equal if they are same, which they aren't if
      // we get here.
      return false;
  }
}

bool wrenMapIsValidKey(Value arg)
{
  return !arg.isObj() || arg.is<ObjClass>() || arg.is<ObjRange>() ||
         arg.is<ObjString>();
}
