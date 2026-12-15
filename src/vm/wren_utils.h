#ifndef wren_utils_h
#define wren_utils_h

#include <memory>
#include <new>
#include <string_view>
#include <type_traits>
#include <utility>

#include "wren.hpp"
#include "wren_common.h"

// Reusable data structures and other utility functions.

// Forward declare this here to break a cycle between wren_utils.h and
// wren_value.h.
struct ObjString;

// Defined in wren_vm.cpp: see wren_vm.h.
void* wrenReallocate(WrenVM* vm, void* memory, size_t oldSize, size_t newSize);

// Returns the smallest power of two that is equal to or greater than [n].
int wrenPowerOf2Ceil(int n);

// Something allocated by the VM's allocator, with one owner that destroys it and
// gives the memory back.
template <typename T>
struct VmDelete
{
  WrenVM* vm;

  void operator()(T* object) const
  {
    std::destroy_at(object);
    wrenReallocate(vm, object, 0, 0);
  }
};

template <typename T>
using VmPtr = std::unique_ptr<T, VmDelete<T>>;

template <typename T, typename... Args>
VmPtr<T> makeVmPtr(WrenVM* vm, Args&&... args)
{
  void* memory = wrenReallocate(vm, nullptr, 0, sizeof(T));
  return VmPtr<T>(new (memory) T(std::forward<Args>(args)...), {vm});
}

// The same for an array, whose elements are left uninitialized.
template <typename T>
struct VmDelete<T[]>
{
  static_assert(std::is_trivially_destructible_v<T>);

  WrenVM* vm;

  void operator()(T* elements) const { wrenReallocate(vm, elements, 0, 0); }
};

template <typename T>
using VmArray = std::unique_ptr<T[], VmDelete<T[]>>;

template <typename T>
VmArray<T> makeVmArray(WrenVM* vm, size_t count)
{
  void* memory = wrenReallocate(vm, nullptr, 0, sizeof(T) * count);
  return VmArray<T>(static_cast<T*>(memory), {vm});
}

// Changes the number of elements [array] has room for.
template <typename T>
void resizeVmArray(VmArray<T>& array, size_t oldCount, size_t newCount)
{
  static_assert(std::is_trivially_copyable_v<T>);

  // The array stays the owner of the old memory meanwhile: this may collect
  // garbage, and the collector looks at it.
  void* memory = wrenReallocate(array.get_deleter().vm, array.get(),
                                oldCount * sizeof(T), newCount * sizeof(T));
  static_cast<void>(array.release());
  array.reset(static_cast<T*>(memory));
}

// A growable array whose memory comes from the VM's allocator.
template <typename T>
struct Buffer
{
  static_assert(std::is_trivially_copyable_v<T>);

  T* data = nullptr;
  int count = 0;
  int capacity = 0;
  WrenVM* vm;

  explicit Buffer(WrenVM* vm) : vm(vm) {}
  ~Buffer() { if (data != nullptr) wrenReallocate(vm, data, 0, 0); }

  Buffer(const Buffer&) = delete;
  Buffer& operator=(const Buffer&) = delete;

  T& operator[](int index) { return data[index]; }
  const T& operator[](int index) const { return data[index]; }

  T* begin() { return data; }
  T* end() { return data + count; }
  const T* begin() const { return data; }
  const T* end() const { return data + count; }

  // Frees the elements and leaves the buffer empty.
  void clear()
  {
    wrenReallocate(vm, data, 0, 0);
    data = nullptr;
    count = 0;
    capacity = 0;
  }

  // Changes the number of elements there is room for, which is never less than
  // there are.
  void setCapacity(int newCapacity)
  {
    data = static_cast<T*>(wrenReallocate(vm, data, capacity * sizeof(T),
                                          newCapacity * sizeof(T)));
    capacity = newCapacity;
  }

  // Appends [times] copies of [value].
  void fill(T value, int times)
  {
    if (capacity < count + times) setCapacity(wrenPowerOf2Ceil(count + times));
    for (int i = 0; i < times; i++) data[count++] = value;
  }

  void write(T value) { fill(value, 1); }
};

using ByteBuffer = Buffer<uint8_t>;
using IntBuffer = Buffer<int>;

// The names of methods, variables or fields. The index of a name is its symbol.
// Nothing but wrenSymbolTableAdd() may add one.
struct SymbolTable : Buffer<ObjString*>
{
  using Buffer::Buffer;

  // A hash table of the symbols, with -1 in the empty slots: open addressing with
  // linear probing. A table of few names has none, they are compared one by one.
  IntBuffer slots{vm};
};

// Adds name to the symbol table. Returns the index of it in the table.
int wrenSymbolTableAdd(SymbolTable& symbols, std::string_view name);

// Adds name to the symbol table. Returns the index of it in the table. Will
// use an existing symbol if already present.
int wrenSymbolTableEnsure(SymbolTable& symbols, std::string_view name);

// Looks up name in the symbol table. Returns its index if found or -1 if not.
int wrenSymbolTableFind(const SymbolTable& symbols, std::string_view name);

void wrenBlackenSymbolTable(WrenVM* vm, const SymbolTable& symbols);

// Returns the number of bytes needed to encode [value] in UTF-8.
//
// Returns 0 if [value] is too large to encode.
int wrenUtf8EncodeNumBytes(int value);

// Encodes value as a series of bytes in [bytes], which is assumed to be large
// enough to hold the encoded result.
//
// Returns the number of written bytes.
int wrenUtf8Encode(int value, uint8_t* bytes);

// Decodes the UTF-8 sequence starting at [bytes] (which has max [length]),
// returning the code point.
//
// Returns -1 if the bytes are not a valid UTF-8 sequence.
int wrenUtf8Decode(const uint8_t* bytes, uint32_t length);

// Returns the number of bytes in the UTF-8 sequence starting with [byte].
//
// If the character at that index is not the beginning of a UTF-8 sequence,
// returns 0.
int wrenUtf8DecodeNumBytes(uint8_t byte);

// Validates that [value] is within `[0, count)`. Also allows
// negative indices which map backwards from the end. Returns the valid positive
// index value. If invalid, returns `UINT32_MAX`.
uint32_t wrenValidateIndex(uint32_t count, int64_t value);

#endif
