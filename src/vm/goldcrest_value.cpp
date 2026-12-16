#include <algorithm>
#include <bit>
#include <cmath>
#include <cstdio>
#include <cstring>

#include "goldcrest.hpp"
#include "goldcrest_value.h"
#include "goldcrest_vm.h"

#if GOLDCREST_DEBUG_TRACE_MEMORY
  #include "goldcrest_debug.h"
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
static T* newObj(GoldcrestVM* vm, ObjClass* classObj, size_t extraBytes,
                 Args&&... args)
{
  const size_t size = sizeof(T) + extraBytes;
  vm->countBytes(size);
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

ObjClass* ObjClass::createRaw(GoldcrestVM* vm, int numFields, ObjString* name)
{
  return newObj<ObjClass>(vm, nullptr, 0, vm, numFields, name);
}

void ObjClass::bindSuperclass(ObjClass* superclass)
{
  ASSERT(superclass != nullptr, "Must have superclass.");

  this->superclass = superclass;

  // Include the superclass in the total number of fields.
  if (numFields != -1)
  {
    numFields += superclass->numFields;
  }
  else
  {
    ASSERT(superclass->numFields == 0,
           "A foreign class cannot inherit from a class with fields.");
  }

  // Inherit methods from its superclass.
  for (int i = 0; i < superclass->methods.count; i++)
  {
    bindMethod(i, superclass->methods[i]);
  }
}

ObjClass* ObjClass::create(GoldcrestVM* vm, ObjClass* superclass, int numFields,
                           ObjString* name)
{
  // Nothing else may hold the superclass: it can be what a call returned.
  Root superclassRoot(vm, superclass);

  // Create the metaclass.
  ObjString* metaclassName = ObjString::format(vm, "{} metaclass", name);
  Root metaclassNameRoot(vm, metaclassName);

  ObjClass* metaclass = createRaw(vm, 0, metaclassName);
  metaclass->classObj = vm->classClass;

  // Make sure the metaclass isn't collected when we allocate the class.
  Root metaclassRoot(vm, metaclass);

  // Metaclasses always inherit Class and do not parallel the non-metaclass
  // hierarchy.
  metaclass->bindSuperclass(vm->classClass);

  ObjClass* classObj = createRaw(vm, numFields, name);

  // Make sure the class isn't collected while the inherited methods are being
  // bound.
  Root classRoot(vm, classObj);

  classObj->classObj = metaclass;
  classObj->bindSuperclass(superclass);

  return classObj;
}

void ObjClass::bindMethod(int symbol, Method method)
{
  // Make sure the buffer is big enough to contain the symbol's index.
  if (symbol >= methods.count)
  {
    methods.fill(Method(), symbol - methods.count + 1);
  }

  methods[symbol] = method;
}

ObjClosure* ObjClosure::create(GoldcrestVM* vm, ObjFn* fn)
{
  ObjClosure* closure = newObj<ObjClosure>(
      vm, vm->fnClass, sizeof(ObjUpvalue*) * fn->numUpvalues, fn);

  // Clear the upvalue array. We need to do this in case a GC is triggered
  // after the closure is created but before the upvalue array is populated.
  for (int i = 0; i < fn->numUpvalues; i++) closure->upvalues[i] = nullptr;

  return closure;
}

ObjFiber* ObjFiber::create(GoldcrestVM* vm, ObjClosure* closure)
{
  // Allocate the arrays before the fiber in case it triggers a GC.
  auto frames = makeVmArray<CallFrame>(vm, INITIAL_CALL_FRAMES);

  // Add one slot for the unused implicit receiver slot that the compiler
  // assumes all functions have.
  int stackCapacity = closure == nullptr
      ? 1
      : static_cast<int>(
            std::bit_ceil(static_cast<unsigned>(closure->fn->maxSlots + 1)));
  auto stack = makeVmArray<Value>(vm, stackCapacity);

  ObjFiber* fiber = newObj<ObjFiber>(vm, vm->fiberClass, 0, std::move(stack),
                                     stackCapacity, std::move(frames),
                                     INITIAL_CALL_FRAMES);

  if (closure != nullptr)
  {
    // Initialize the first call frame.
    fiber->pushFrame(closure, fiber->stack.get());

    // The first slot always holds the closure.
    *fiber->stackTop++ = Value(closure);
  }

  return fiber;
}

void ObjFiber::growFrames()
{
  const int capacity = frameCapacity * 2;
  resizeVmArray(frames, frameCapacity, capacity);
  frameCapacity = capacity;
}

void ObjFiber::growStack(int needed)
{
  const int capacity = static_cast<int>(
      std::bit_ceil(static_cast<unsigned>(needed)));

  Value* oldStart = stack.get();
  resizeVmArray(stack, stackCapacity, capacity);
  stackCapacity = capacity;

  // If the reallocation moves the stack, then we need to recalculate every
  // pointer that points into the old stack to into the same relative distance
  // in the new stack. We have to be a little careful about how these are
  // calculated because pointer subtraction is only well-defined within a
  // single array, hence the slightly redundant-looking arithmetic below.
  Value* start = stack.get();
  if (start != oldStart)
  {
    // The slots of the API.
    GoldcrestVM* vm = stack.get_deleter().vm;
    if (vm->apiStack >= oldStart && vm->apiStack <= stackTop)
    {
      vm->apiStack = start + (vm->apiStack - oldStart);
    }

    // Stack pointer for each call frame.
    for (int i = 0; i < numFrames; i++)
    {
      CallFrame& frame = frames[i];
      frame.stackStart = start + (frame.stackStart - oldStart);
    }

    // Open upvalues.
    for (ObjUpvalue* upvalue = openUpvalues;
         upvalue != nullptr;
         upvalue = upvalue->nextOpen)
    {
      upvalue->value = start + (upvalue->value - oldStart);
    }

    stackTop = start + (stackTop - oldStart);
  }
}

ObjForeign* ObjForeign::create(GoldcrestVM* vm, ObjClass* classObj, size_t size)
{
  ObjForeign* object = newObj<ObjForeign>(vm, classObj, size,
                                          classObj->foreign.finalize);

  // Zero out the bytes.
  memset(object->data, 0, size);
  return object;
}

ObjFn* ObjFn::create(GoldcrestVM* vm, ObjModule* module, int maxSlots)
{
  auto debug = makeVmPtr<FnDebug>(vm, vm);
  return newObj<ObjFn>(vm, vm->fnClass, 0, vm, module, maxSlots,
                       std::move(debug));
}

void ObjFn::setName(std::string_view name)
{
  auto copy = makeVmArray<char>(code.vm, name.size() + 1);
  name.copy(copy.get(), name.size());
  copy[name.size()] = '\0';
  debug->name = std::move(copy);
}

ObjInstance* ObjInstance::create(GoldcrestVM* vm, ObjClass* classObj)
{
  ObjInstance* instance = newObj<ObjInstance>(
      vm, classObj, sizeof(Value) * classObj->numFields);

  // Initialize fields to null.
  for (int i = 0; i < classObj->numFields; i++)
  {
    instance->fields[i] = NULL_VAL;
  }

  return instance;
}

ObjList* ObjList::create(GoldcrestVM* vm, uint32_t numElements)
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

void ObjList::insert(uint32_t index, Value value)
{
  Root valueRoot(elements.vm, value);

  // Add a slot at the end of the list.
  elements.write(NULL_VAL);

  // Shift the existing elements down.
  for (uint32_t i = elements.count - 1; i > index; i--)
  {
    elements[i] = elements[i - 1];
  }

  // Store the new element.
  elements[index] = value;
}

int ObjList::indexOf(Value value) const
{
  for (int i = 0; i < elements.count; i++)
  {
    if (elements[i].equals(value)) return i;
  }

  return -1;
}

Value ObjList::removeAt(uint32_t index)
{
  Value removed = elements[index];

  Root removedRoot(elements.vm, removed);

  // Shift items up.
  for (int i = index; i < elements.count - 1; i++)
  {
    elements[i] = elements[i + 1];
  }

  // If we have too much excess capacity, shrink it.
  if (elements.capacity / GROW_FACTOR >= elements.count)
  {
    elements.setCapacity(elements.capacity / GROW_FACTOR);
  }

  elements.count--;
  return removed;
}

ObjMap* ObjMap::create(GoldcrestVM* vm)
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

bool ObjMap::isValidKey(Value key)
{
  return !key.isObj() || key.is<ObjClass>() || key.is<ObjRange>() ||
         key.is<ObjString>();
}

uint32_t ObjMap::findEntry(Value key, uint32_t* slot) const
{
  // The key of a removed entry is equal to none.
  if (numSlots == 0)
  {
    for (uint32_t i = first; i < used; i++)
    {
      if (entries[i].key.equals(key)) return i;
    }

    return NO_ENTRY;
  }

  // There always is an empty slot to stop at: the entries have less room than
  // there are slots.
  Probe probe(hashValue(key), numSlots);
  uint32_t index;
  while ((index = slots[probe.slot()]) != NO_ENTRY &&
         !entries[index].key.equals(key))
  {
    probe.next();
  }

  *slot = probe.slot();
  return index;
}

void ObjMap::rebuild()
{
  GoldcrestVM* vm = entries.get_deleter().vm;

  uint32_t newRoom = SMALL_MAP_ROOM;
  uint32_t newNumSlots = 0;
  if (count * GROW_FACTOR > newRoom)
  {
    // Three quarters of the slots get an entry at most. Fewer would take more
    // memory, but reduce collisions which makes lookup faster.
    newNumSlots = std::bit_ceil(count * GROW_FACTOR / 3 * 4);
    newRoom = newNumSlots / 4 * 3;
  }

  auto newEntries = makeVmArray<MapEntry>(vm, newRoom);
  VmArray<uint32_t> newSlots(nullptr, {vm});
  if (newNumSlots > 0)
  {
    newSlots = makeVmArray<uint32_t>(vm, newNumSlots);
    std::fill_n(newSlots.get(), newNumSlots, NO_ENTRY);
  }

  uint32_t newUsed = 0;
  for (uint32_t i = first; i < used; i++)
  {
    const MapEntry& entry = entries[i];
    if (entry.key.isUndefined()) continue;

    if (newNumSlots > 0)
    {
      // The keys are all different, so any empty slot will do.
      Probe probe(hashValue(entry.key), newNumSlots);
      while (newSlots[probe.slot()] != NO_ENTRY) probe.next();
      newSlots[probe.slot()] = newUsed;
    }

    newEntries[newUsed++] = entry;
  }

  entries = std::move(newEntries);
  slots = std::move(newSlots);
  room = newRoom;
  numSlots = newNumSlots;
  used = newUsed;
  first = 0;
}

Value ObjMap::get(Value key) const
{
  uint32_t slot = 0;
  const uint32_t index = findEntry(key, &slot);
  return index != NO_ENTRY ? entries[index].value : UNDEFINED_VAL;
}

void ObjMap::set(Value key, Value value)
{
  uint32_t slot = 0;
  const uint32_t index = findEntry(key, &slot);
  if (index != NO_ENTRY)
  {
    // Already present, so just replace the value.
    entries[index].value = value;
    return;
  }

  // Make room first if there is none, or if there is far too much of it.
  if (used == room ||
      (numSlots > 0 && count < room / 8))
  {
    rebuild();
    findEntry(key, &slot);
  }

  if (numSlots > 0) slots[slot] = used;
  entries[used++] = {key, value};
  count++;
}

void ObjMap::clear()
{
  entries.reset();
  slots.reset();
  room = 0;
  numSlots = 0;
  count = 0;
  used = 0;
  first = 0;
}

Value ObjMap::remove(Value key)
{
  uint32_t slot = 0;
  const uint32_t index = findEntry(key, &slot);
  if (index == NO_ENTRY) return NULL_VAL;

  const Value value = entries[index].value;
  entries[index] = {UNDEFINED_VAL, NULL_VAL};
  count--;

  if (count == 0)
  {
    // Removed the last item, so free the arrays.
    clear();
    return value;
  }

  // A map that is emptied from its beginning, as a queue is, would otherwise be
  // slower and slower to iterate over.
  while (entries[first].key.isUndefined()) first++;

  return value;
}

ObjModule* ObjModule::create(GoldcrestVM* vm, ObjString* name)
{
  // Modules are never used as first-class objects, so don't need a class.
  return newObj<ObjModule>(vm, nullptr, 0, vm, name);
}

ObjRange* ObjRange::create(GoldcrestVM* vm, double from, double to,
                           bool isInclusive)
{
  return newObj<ObjRange>(vm, vm->rangeClass, 0, from, to, isInclusive);
}

// Creates a new string object with a null-terminated buffer large enough to
// hold a string of [length] but does not fill in the bytes.
//
// The caller is expected to fill in the buffer and then calculate the string's
// hash.
static ObjString* allocateString(GoldcrestVM* vm, size_t length)
{
  ObjString* string = newObj<ObjString>(vm, vm->stringClass, length + 1,
                                        static_cast<uint32_t>(length));
  string->value[length] = '\0';
  return string;
}

uint32_t ObjString::hashOf(std::string_view text)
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
  string->hash = ObjString::hashOf(string->text());
}

ObjString* ObjString::create(GoldcrestVM* vm, std::string_view text)
{
  return concatenate(vm, {text});
}

ObjString* ObjString::concatenate(GoldcrestVM* vm,
                                  std::initializer_list<std::string_view> parts)
{
  size_t length = 0;
  for (std::string_view part : parts) length += part.size();

  ObjString* string = allocateString(vm, length);

  char* end = string->value;
  for (std::string_view part : parts) end += part.copy(end, part.size());

  hashString(string);
  return string;
}

ObjString* ObjString::join(GoldcrestVM* vm, const ObjList* strings,
                           std::string_view separator)
{
  if (strings->elements.count == 0) return create(vm, "");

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
  return joined;
}

ObjString* ObjString::fromRange(GoldcrestVM* vm, ObjString* source, int start,
                                uint32_t count, int step)
{
  size_t length = 0;
  for (uint32_t i = 0; i < count; i++)
  {
    length += source->characterAt(start + i * step).size();
  }

  ObjString* result = allocateString(vm, length);

  char* to = result->value;
  for (uint32_t i = 0; i < count; i++)
  {
    const std::string_view character = source->characterAt(start + i * step);
    to += character.copy(to, character.size());
  }

  hashString(result);
  return result;
}

ObjString* ObjString::fromNumber(GoldcrestVM* vm, double number)
{
  char buffer[MAX_NUMBER_TEXT];
  return create(vm, numberText(number, buffer));
}

ObjString* ObjString::fromCodePoint(GoldcrestVM* vm, int codePoint)
{
  int length = utf8::encodedSize(codePoint);
  ASSERT(length != 0, "Value out of range.");

  ObjString* string = allocateString(vm, length);

  utf8::encode(codePoint, string->bytes());
  hashString(string);

  return string;
}

ObjString* ObjString::fromByte(GoldcrestVM* vm, uint8_t byte)
{
  ObjString* string = allocateString(vm, 1);
  string->value[0] = byte;
  hashString(string);
  return string;
}

ObjString* ObjString::format(GoldcrestVM* vm, std::string_view format,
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
  return string;
}

std::string_view ObjString::characterAt(uint32_t index) const
{
  const auto sizeAt = [this](uint32_t at) -> uint32_t
  {
    const uint8_t* byte = reinterpret_cast<const uint8_t*>(value) + at;
    return utf8::decode(byte, length - at) == -1 ? 1 : utf8::sequenceSize(*byte);
  };

  // In the middle of a sequence, unless what comes before is none.
  if ((value[index] & 0xc0) == 0x80)
  {
    for (uint32_t back = 1; back <= 3 && back <= index; back++)
    {
      if ((value[index - back] & 0xc0) == 0x80) continue;
      if (sizeAt(index - back) > back) return {};
      break;
    }
  }

  return text().substr(index, sizeAt(index));
}

ObjString* ObjString::codePointAt(GoldcrestVM* vm, uint32_t index)
{
  ASSERT(index < length, "Index out of bounds.");

  int codePoint = utf8::decode(bytes() + index, length - index);
  if (codePoint == -1)
  {
    // If it isn't a valid UTF-8 sequence, treat it as a single raw byte.
    return create(vm, {value + index, 1});
  }

  return fromCodePoint(vm, codePoint);
}

// Uses the Boyer-Moore-Horspool string matching algorithm.
uint32_t ObjString::find(const ObjString* needle, uint32_t start) const
{
  // Edge case: An empty needle is always found.
  if (needle->length == 0) return start;

  // If the needle goes past the haystack it won't be found.
  if (start + needle->length > length) return UINT32_MAX;

  // If the startIndex is too far it also won't be found.
  if (start >= length) return UINT32_MAX;

  // Filling the table below takes longer than going through a short haystack.
  // And for a single character nothing is as fast as memchr(), which this is.
  if (needle->length == 1 || length - start < 256)
  {
    const size_t found = text().find(needle->text(), start);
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
  uint32_t range = length - needle->length;

  for (uint32_t index = start; index <= range; )
  {
    // Compare the last character in the haystack's window to the last character
    // in the needle. If it matches, see if the whole needle matches.
    char c = value[index + needleEnd];
    if (lastChar == c &&
        memcmp(value + index, needle->value, needleEnd) == 0)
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

ObjUpvalue* ObjUpvalue::create(GoldcrestVM* vm, ObjFiber* fiber, Value* value)
{
  // Upvalues are never used as first-class objects, so don't need a class.
  return newObj<ObjUpvalue>(vm, nullptr, 0, fiber, value);
}

void GoldcrestVM::mark(Obj* obj)
{
  if (obj == nullptr) return;

  // Stop if the object is already darkened so we don't get stuck in a cycle.
  if (obj->isDark) return;

  // It's been reached.
  obj->isDark = true;

  // Add it to the gray list so it can be recursively explored for
  // more marks later.
  if (grayCount >= grayCapacity)
  {
    grayCapacity = grayCount * 2;
    gray = static_cast<Obj**>(options.reallocate(
        gray, grayCapacity * sizeof(Obj*), options.host));
  }

  gray[grayCount++] = obj;
}

void GoldcrestVM::mark(Value value)
{
  if (value.isObj()) mark(value.asObj());
}

void GoldcrestVM::mark(const ValueBuffer& buffer)
{
  for (Value value : buffer) mark(value);
}

static void blacken(GoldcrestVM* vm, ObjClass* classObj)
{
  // The metaclass.
  vm->mark(classObj->classObj);

  // The superclass.
  vm->mark(classObj->superclass);

  // Method function objects.
  for (const Method& method : classObj->methods)
  {
    if (method.type == MethodType::Block) vm->mark(method.as.closure);
  }

  vm->mark(classObj->name);

  vm->mark(classObj->attributes);

  // Keep track of how much memory is still in use.
  vm->bytesAllocated += sizeof(ObjClass);
  vm->bytesAllocated += classObj->methods.capacity * sizeof(Method);
}

static void blacken(GoldcrestVM* vm, ObjClosure* closure)
{
  // Mark the function.
  vm->mark(closure->fn);

  // Mark the upvalues.
  for (int i = 0; i < closure->fn->numUpvalues; i++)
  {
    vm->mark(closure->upvalues[i]);
  }

  // Keep track of how much memory is still in use.
  vm->bytesAllocated += sizeof(ObjClosure);
  vm->bytesAllocated += sizeof(ObjUpvalue*) * closure->fn->numUpvalues;
}

static void blacken(GoldcrestVM* vm, ObjFiber* fiber)
{
  // Stack functions.
  for (int i = 0; i < fiber->numFrames; i++)
  {
    vm->mark(fiber->frames[i].closure);
  }

  // Stack variables.
  for (Value* slot = fiber->stack.get(); slot < fiber->stackTop; slot++)
  {
    vm->mark(*slot);
  }

  // Open upvalues.
  ObjUpvalue* upvalue = fiber->openUpvalues;
  while (upvalue != nullptr)
  {
    vm->mark(upvalue);
    upvalue = upvalue->nextOpen;
  }

  // The caller.
  vm->mark(fiber->caller);
  vm->mark(fiber->error);

  // Keep track of how much memory is still in use.
  vm->bytesAllocated += sizeof(ObjFiber);
  vm->bytesAllocated += fiber->frameCapacity * sizeof(CallFrame);
  vm->bytesAllocated += fiber->stackCapacity * sizeof(Value);
}

static void blacken(GoldcrestVM* vm, ObjFn* fn)
{
  // Mark the constants.
  vm->mark(fn->constants);

  // Mark the module it belongs to, in case it's been unloaded.
  vm->mark(fn->module);

  // Keep track of how much memory is still in use.
  vm->bytesAllocated += sizeof(ObjFn);
  vm->bytesAllocated += sizeof(uint8_t) * fn->code.capacity;
  vm->bytesAllocated += sizeof(Value) * fn->constants.capacity;

  // The debug line number buffer.
  vm->bytesAllocated += sizeof(int) * fn->code.capacity;
  // TODO: What about the function name?
}

static void blacken(GoldcrestVM* vm, ObjForeign* foreign)
{
  // TODO: Keep track of how much memory the foreign object uses. We can store
  // this in each foreign object, but it will balloon the size. We may not want
  // that much overhead. One option would be to let the foreign class register
  // a C function that returns a size for the object. That way the VM doesn't
  // always have to explicitly store it.
}

static void blacken(GoldcrestVM* vm, ObjInstance* instance)
{
  vm->mark(instance->classObj);

  // Mark the fields.
  for (int i = 0; i < instance->classObj->numFields; i++)
  {
    vm->mark(instance->fields[i]);
  }

  // Keep track of how much memory is still in use.
  vm->bytesAllocated += sizeof(ObjInstance);
  vm->bytesAllocated += sizeof(Value) * instance->classObj->numFields;
}

static void blacken(GoldcrestVM* vm, ObjList* list)
{
  // Mark the elements.
  vm->mark(list->elements);

  // Keep track of how much memory is still in use.
  vm->bytesAllocated += sizeof(ObjList);
  vm->bytesAllocated += sizeof(Value) * list->elements.capacity;
}

static void blacken(GoldcrestVM* vm, ObjMap* map)
{
  // Mark the entries.
  for (uint32_t i = map->first; i < map->used; i++)
  {
    const MapEntry& entry = map->entries[i];
    if (entry.key.isUndefined()) continue;

    vm->mark(entry.key);
    vm->mark(entry.value);
  }

  // Keep track of how much memory is still in use.
  vm->bytesAllocated += sizeof(ObjMap);
  vm->bytesAllocated += sizeof(MapEntry) * map->room;
  vm->bytesAllocated += sizeof(uint32_t) * map->numSlots;
}

static void blacken(GoldcrestVM* vm, ObjModule* module)
{
  // Top-level variables.
  vm->mark(module->variables);

  module->variableNames.mark();

  vm->mark(module->name);

  // Keep track of how much memory is still in use.
  vm->bytesAllocated += sizeof(ObjModule);
}

static void blacken(GoldcrestVM* vm, ObjRange* range)
{
  // Keep track of how much memory is still in use.
  vm->bytesAllocated += sizeof(ObjRange);
}

static void blacken(GoldcrestVM* vm, ObjString* string)
{
  // Keep track of how much memory is still in use.
  vm->bytesAllocated += sizeof(ObjString) + string->length + 1;
}

static void blacken(GoldcrestVM* vm, ObjUpvalue* upvalue)
{
  // Mark the closed-over object (in case it is closed), or else the fiber that
  // has it on its stack.
  vm->mark(upvalue->closed);
  vm->mark(upvalue->fiber);

  // Keep track of how much memory is still in use.
  vm->bytesAllocated += sizeof(ObjUpvalue);
}

static void blackenObject(GoldcrestVM* vm, Obj* obj)
{
#if GOLDCREST_DEBUG_TRACE_MEMORY
  printf("mark ");
  goldcrestDumpValue(Value(obj));
  printf(" @ %p\n", obj);
#endif

  // Traverse the object's fields.
  visit(obj, [vm](auto* object) { blacken(vm, object); });
}

void GoldcrestVM::markReachable()
{
  while (grayCount > 0)
  {
    // Pop an item from the gray stack.
    Obj* obj = gray[--grayCount];
    blackenObject(this, obj);
  }
}

void Obj::destroy()
{
#if GOLDCREST_DEBUG_TRACE_MEMORY
  // Not its value: what it refers to may be gone.
  printf("free %p\n", static_cast<void*>(this));
#endif

  if (type == ObjType::Foreign)
  {
    ObjForeign* foreign = static_cast<ObjForeign*>(this);
    if (foreign->finalize != nullptr) foreign->finalize(foreign->data);
  }

  visit(this, [](auto* object) { std::destroy_at(object); });
}

bool Obj::hasSameData(const Obj* other) const
{
  if (type != other->type) return false;

  switch (type)
  {
    case ObjType::Range:
    {
      const ObjRange* a = static_cast<const ObjRange*>(this);
      const ObjRange* b = static_cast<const ObjRange*>(other);
      return a->from == b->from && a->to == b->to &&
             a->isInclusive == b->isInclusive;
    }

    case ObjType::String:
    {
      const ObjString* a = static_cast<const ObjString*>(this);
      const ObjString* b = static_cast<const ObjString*>(other);
      return a->hash == b->hash && a->text() == b->text();
    }

    default:
      return false;
  }
}
