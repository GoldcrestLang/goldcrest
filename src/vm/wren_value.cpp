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
// The initial (and minimum) capacity of a non-empty list or map object.
static constexpr int MIN_CAPACITY = 16;

// The rate at which a collection's capacity grows when the size exceeds the
// current capacity. The new capacity will be determined by *multiplying* the
// old capacity by this. Growing geometrically is necessary to ensure that
// adding to a collection has O(1) amortized complexity.
static constexpr int GROW_FACTOR = 2;

// The maximum percentage of map entries that can be filled before the map is
// grown. A lower load takes more memory but reduces collisions which makes
// lookup faster.
static constexpr int MAP_LOAD_PERCENT = 75;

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
  void* memory = wrenReallocate(vm, nullptr, 0, sizeof(T) + extraBytes);
  T* object = new (memory) T(std::forward<Args>(args)...);
  object->classObj = classObj;
  object->next = vm->first;
  vm->first = object;
  return object;
}

// Calls [function] with [obj] as the type it is of.
template <typename Function>
static void visit(Obj* obj, Function function)
{
  switch (obj->type)
  {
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
  ObjForeign* object = newObj<ObjForeign>(vm, classObj, size);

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
  // Hash the raw bits of the value.
  return hashBits(std::bit_cast<uint64_t>(num));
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
      return hashNumber(fn->arity) ^ hashNumber(fn->code.count);
    }

    case ObjType::Range:
    {
      ObjRange* range = static_cast<ObjRange*>(object);
      return hashNumber(range->from) ^ hashNumber(range->to);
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
  return value.isObj() ? hashObject(value.asObj()) : hashBits(value.bits());
}

// Looks for an entry with [key] in an array of [capacity] [entries].
//
// If found, sets [result] to point to it and returns `true`. Otherwise,
// returns `false` and points [result] to the entry where the key/value pair
// should be inserted.
static bool findEntry(MapEntry* entries, uint32_t capacity, Value key,
                      MapEntry** result)
{
  // If there is no entry array (an empty map), we definitely won't find it.
  if (capacity == 0) return false;

  // Figure out where to insert it in the table. Use open addressing and
  // basic linear probing.
  uint32_t startIndex = hashValue(key) % capacity;
  uint32_t index = startIndex;

  // If we pass a tombstone and don't end up finding the key, its entry will
  // be re-used for the insert.
  MapEntry* tombstone = nullptr;

  // Walk the probe sequence until we've tried every slot.
  do
  {
    MapEntry* entry = &entries[index];

    if (entry->key.isUndefined())
    {
      // If we found an empty slot, the key is not in the table. If we found a
      // slot that contains a deleted key, we have to keep looking.
      if (entry->value.isFalse())
      {
        // We found an empty slot, so we've reached the end of the probe
        // sequence without finding the key. If we passed a tombstone, then
        // that's where we should insert the item, otherwise, put it here at
        // the end of the sequence.
        *result = tombstone != nullptr ? tombstone : entry;
        return false;
      }
      else
      {
        // We found a tombstone. We need to keep looking in case the key is
        // after it, but we'll use this entry as the insertion point if the
        // key ends up not being found.
        if (tombstone == nullptr) tombstone = entry;
      }
    }
    else if (wrenValuesEqual(entry->key, key))
    {
      // We found the key.
      *result = entry;
      return true;
    }

    // Try the next slot.
    index = (index + 1) % capacity;
  }
  while (index != startIndex);

  // If we get here, the table is full of tombstones. Return the first one we
  // found.
  ASSERT(tombstone != nullptr, "Map should have tombstones or empty entries.");
  *result = tombstone;
  return false;
}

// Inserts [key] and [value] in the array of [entries] with the given
// [capacity].
//
// Returns `true` if this is the first time [key] was added to the map.
static bool insertEntry(MapEntry* entries, uint32_t capacity,
                        Value key, Value value)
{
  ASSERT(entries != nullptr, "Should ensure capacity before inserting.");

  MapEntry* entry;
  if (findEntry(entries, capacity, key, &entry))
  {
    // Already present, so just replace the value.
    entry->value = value;
    return false;
  }
  else
  {
    entry->key = key;
    entry->value = value;
    return true;
  }
}

// Updates [map]'s entry array to [capacity].
static void resizeMap(WrenVM* vm, ObjMap* map, uint32_t capacity)
{
  // Create the new empty hash table.
  auto entries = makeVmArray<MapEntry>(vm, capacity);
  for (uint32_t i = 0; i < capacity; i++)
  {
    entries[i] = {UNDEFINED_VAL, FALSE_VAL};
  }

  // Re-add the existing entries.
  for (uint32_t i = 0; i < map->capacity; i++)
  {
    const MapEntry& entry = map->entries[i];

    // Don't copy empty entries or tombstones.
    if (entry.key.isUndefined()) continue;

    insertEntry(entries.get(), capacity, entry.key, entry.value);
  }

  // Replace the array.
  map->entries = std::move(entries);
  map->capacity = capacity;
}

Value wrenMapGet(const ObjMap* map, Value key)
{
  MapEntry* entry;
  if (findEntry(map->entries.get(), map->capacity, key, &entry)) return entry->value;

  return UNDEFINED_VAL;
}

void wrenMapSet(WrenVM* vm, ObjMap* map, Value key, Value value)
{
  // If the map is getting too full, make room first.
  if (map->count + 1 > map->capacity * MAP_LOAD_PERCENT / 100)
  {
    // Figure out the new hash table size.
    uint32_t capacity = map->capacity * GROW_FACTOR;
    if (capacity < MIN_CAPACITY) capacity = MIN_CAPACITY;

    resizeMap(vm, map, capacity);
  }

  if (insertEntry(map->entries.get(), map->capacity, key, value))
  {
    // A new key was added.
    map->count++;
  }
}

void wrenMapClear(ObjMap* map)
{
  map->entries.reset();
  map->capacity = 0;
  map->count = 0;
}

Value wrenMapRemoveKey(WrenVM* vm, ObjMap* map, Value key)
{
  MapEntry* entry;
  if (!findEntry(map->entries.get(), map->capacity, key, &entry)) return NULL_VAL;

  // Remove the entry from the map. Set this value to true, which marks it as a
  // deleted slot. When searching for a key, we will stop on empty slots, but
  // continue past deleted slots.
  Value value = entry->value;
  entry->key = UNDEFINED_VAL;
  entry->value = TRUE_VAL;

  Root valueRoot(vm, value);

  map->count--;

  if (map->count == 0)
  {
    // Removed the last item, so free the array.
    wrenMapClear(map);
  }
  else if (map->capacity > MIN_CAPACITY &&
           map->count < map->capacity / GROW_FACTOR * MAP_LOAD_PERCENT / 100)
  {
    uint32_t capacity = map->capacity / GROW_FACTOR;
    if (capacity < MIN_CAPACITY) capacity = MIN_CAPACITY;

    // The map is getting empty, so shrink the entry array back down.
    // TODO: Should we do this less aggressively than we grow?
    resizeMap(vm, map, capacity);
  }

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

// Calculates and stores the hash code for [string].
static void hashString(ObjString* string)
{
  // FNV-1a hash. See: http://www.isthe.com/chongo/tech/comp/fnv/
  uint32_t hash = 2166136261u;

  // This is O(n) on the length of the string, but we only call this when a new
  // string is created. Since the creation is also O(n) (to copy/initialize all
  // the bytes), we allow this here.
  for (uint32_t i = 0; i < string->length; i++)
  {
    hash ^= string->value[i];
    hash *= 16777619;
  }

  string->hash = hash;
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
  for (uint32_t i = 0; i < map->capacity; i++)
  {
    const MapEntry& entry = map->entries[i];
    if (entry.key.isUndefined()) continue;

    wrenGrayValue(vm, entry.key);
    wrenGrayValue(vm, entry.value);
  }

  // Keep track of how much memory is still in use.
  vm->bytesAllocated += sizeof(ObjMap);
  vm->bytesAllocated += sizeof(MapEntry) * map->capacity;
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

void wrenFreeObj(WrenVM* vm, Obj* obj)
{
#if WREN_DEBUG_TRACE_MEMORY
  printf("free ");
  wrenDumpValue(Value(obj));
  printf(" @ %p\n", obj);
#endif

  if (obj->type == ObjType::Foreign)
  {
    wrenFinalizeForeign(vm, static_cast<ObjForeign*>(obj));
  }

  visit(obj, [](auto* object) { std::destroy_at(object); });
  wrenReallocate(vm, obj, 0, 0);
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
