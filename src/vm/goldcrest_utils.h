#ifndef goldcrest_utils_h
#define goldcrest_utils_h

#include <bit>
#include <memory>
#include <new>
#include <span>
#include <string_view>
#include <type_traits>
#include <utility>

#include "goldcrest.hpp"
#include "goldcrest_common.h"

// Reusable data structures and other utility functions.

// Forward declare this here to break a cycle between goldcrest_utils.h and
// goldcrest_value.h.
struct ObjString;

// Defined in goldcrest_vm.cpp: see goldcrest_vm.h.
void* goldcrestReallocate(GoldcrestVM* vm, void* memory, size_t oldSize,
                        size_t newSize);

// Something allocated by the VM's allocator, with one owner that destroys it and
// gives the memory back.
template <typename T>
struct VmDelete
{
  GoldcrestVM* vm;

  void operator()(T* object) const
  {
    std::destroy_at(object);
    goldcrestReallocate(vm, object, 0, 0);
  }
};

template <typename T>
using VmPtr = std::unique_ptr<T, VmDelete<T>>;

template <typename T, typename... Args>
VmPtr<T> makeVmPtr(GoldcrestVM* vm, Args&&... args)
{
  void* memory = goldcrestReallocate(vm, nullptr, 0, sizeof(T));
  return VmPtr<T>(new (memory) T(std::forward<Args>(args)...), {vm});
}

// The same for an array, whose elements are left uninitialized.
template <typename T>
struct VmDelete<T[]>
{
  static_assert(std::is_trivially_destructible_v<T>);

  GoldcrestVM* vm;

  void operator()(T* elements) const { goldcrestReallocate(vm, elements, 0, 0); }
};

template <typename T>
using VmArray = std::unique_ptr<T[], VmDelete<T[]>>;

template <typename T>
VmArray<T> makeVmArray(GoldcrestVM* vm, size_t count)
{
  void* memory = goldcrestReallocate(vm, nullptr, 0, sizeof(T) * count);
  return VmArray<T>(static_cast<T*>(memory), {vm});
}

// Changes the number of elements [array] has room for.
template <typename T>
void resizeVmArray(VmArray<T>& array, size_t oldCount, size_t newCount)
{
  static_assert(std::is_trivially_copyable_v<T>);

  // The array stays the owner of the old memory meanwhile: this may collect
  // garbage, and the collector looks at it.
  void* memory = goldcrestReallocate(array.get_deleter().vm, array.get(),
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
  GoldcrestVM* vm;

  explicit Buffer(GoldcrestVM* vm) : vm(vm) {}
  ~Buffer() { if (data != nullptr) goldcrestReallocate(vm, data, 0, 0); }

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
    goldcrestReallocate(vm, data, 0, 0);
    data = nullptr;
    count = 0;
    capacity = 0;
  }

  // Changes the number of elements there is room for, which is never less than
  // there are.
  void setCapacity(int newCapacity)
  {
    data = static_cast<T*>(goldcrestReallocate(vm, data, capacity * sizeof(T),
                                             newCapacity * sizeof(T)));
    capacity = newCapacity;
  }

  // Appends [times] copies of [value].
  void fill(T value, int times)
  {
    if (capacity < count + times)
    {
      setCapacity(std::bit_ceil(static_cast<unsigned>(count + times)));
    }
    for (int i = 0; i < times; i++) data[count++] = value;
  }

  void write(T value) { fill(value, 1); }
};

using ByteBuffer = Buffer<uint8_t>;
using IntBuffer = Buffer<int>;

// The names of methods, variables or fields. The index of a name is its symbol.
class SymbolTable : private Buffer<ObjString*>
{
public:
  using Buffer::Buffer;

  using Buffer::begin;
  using Buffer::count;
  using Buffer::end;
  using Buffer::operator[];

  // Adds [name], which must not be there yet, and returns its symbol.
  int add(std::string_view name);

  // Returns the symbol of [name], which is added if need be.
  int ensure(std::string_view name);

  // Returns the symbol of [name], or -1 if there is none.
  int find(std::string_view name) const;

  // Marks the names as still in use: see GoldcrestVM::mark().
  void mark() const;

private:
  // Puts [symbol] in the hash table.
  void addSlot(int symbol);

  // A hash table of the symbols, with -1 in the empty slots: open addressing with
  // linear probing. A table of few names has none, they are compared one by one.
  IntBuffer slots_{vm};
};

// The 32 bits that bitwise operators work on. The detour by way of a wider
// integer is for negative numbers: converting them to an unsigned one right away
// is undefined, and does give other results on other processors. So is converting
// one that has no room there, like infinity: that has none of the bits.
inline uint32_t toBits(double num)
{
  if (!(num > -0x1p63 && num < 0x1p63)) return 0;
  return static_cast<uint32_t>(static_cast<int64_t>(num));
}

// Room for any double converted to a string using "%.14g". Example:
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
inline constexpr size_t MAX_NUMBER_TEXT = 24;

// What "toString" of [number] gives. It may be in [buffer], which has to have room
// for [MAX_NUMBER_TEXT].
std::string_view numberText(double number, std::span<char> buffer);

namespace utf8
{

// Returns the number of bytes needed to encode [codePoint].
//
// Returns 0 if [codePoint] is too large to encode.
int encodedSize(int codePoint);

// Encodes [codePoint] as a series of bytes in [bytes], which is assumed to be
// large enough to hold the encoded result.
//
// Returns the number of written bytes.
int encode(int codePoint, uint8_t* bytes);

// Decodes the sequence starting at [bytes] (which has max [length]), returning
// the code point.
//
// Returns -1 if the bytes are not a valid UTF-8 sequence.
int decode(const uint8_t* bytes, uint32_t length);

// Returns the number of bytes in the sequence starting with [byte].
//
// If the character at that index is not the beginning of a UTF-8 sequence,
// returns 0.
int sequenceSize(uint8_t byte);

}  // namespace utf8

#endif
