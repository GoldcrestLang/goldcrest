#ifndef wren_utils_h
#define wren_utils_h

#include "wren.h"
#include "wren_common.h"

// Reusable data structures and other utility functions.

// Forward declare this here to break a cycle between wren_utils.h and
// wren_value.h.
struct ObjString;

// Defined in wren_vm.cpp: see wren_vm.h.
void* wrenReallocate(WrenVM* vm, void* memory, size_t oldSize, size_t newSize);

// Returns the smallest power of two that is equal to or greater than [n].
int wrenPowerOf2Ceil(int n);

// A growable array whose memory comes from the VM's allocator. It has neither a
// constructor nor a destructor: most buffers are in objects the garbage collector
// allocates and frees, which init() and clear() them by hand.
template <typename T>
struct Buffer
{
  T* data;
  int count;
  int capacity;

  void init()
  {
    data = nullptr;
    capacity = 0;
    count = 0;
  }

  // Frees the elements and leaves the buffer empty.
  void clear(WrenVM* vm)
  {
    wrenReallocate(vm, data, 0, 0);
    init();
  }

  // Appends [times] copies of [value].
  void fill(WrenVM* vm, T value, int times)
  {
    if (capacity < count + times)
    {
      int grown = wrenPowerOf2Ceil(count + times);
      data = static_cast<T*>(wrenReallocate(vm, data, capacity * sizeof(T),
                                            grown * sizeof(T)));
      capacity = grown;
    }

    for (int i = 0; i < times; i++) data[count++] = value;
  }

  void write(WrenVM* vm, T value) { fill(vm, value, 1); }
};

using ByteBuffer = Buffer<uint8_t>;
using IntBuffer = Buffer<int>;
using StringBuffer = Buffer<ObjString*>;

// TODO: Change this to use a map.
using SymbolTable = StringBuffer;

// Initializes the symbol table.
void wrenSymbolTableInit(SymbolTable* symbols);

// Frees all dynamically allocated memory used by the symbol table, but not the
// SymbolTable itself.
void wrenSymbolTableClear(WrenVM* vm, SymbolTable* symbols);

// Adds name to the symbol table. Returns the index of it in the table.
int wrenSymbolTableAdd(WrenVM* vm, SymbolTable* symbols,
                       const char* name, size_t length);

// Adds name to the symbol table. Returns the index of it in the table. Will
// use an existing symbol if already present.
int wrenSymbolTableEnsure(WrenVM* vm, SymbolTable* symbols,
                          const char* name, size_t length);

// Looks up name in the symbol table. Returns its index if found or -1 if not.
int wrenSymbolTableFind(const SymbolTable* symbols,
                        const char* name, size_t length);

void wrenBlackenSymbolTable(WrenVM* vm, SymbolTable* symbolTable);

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
