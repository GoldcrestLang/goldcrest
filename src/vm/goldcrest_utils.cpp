#include <algorithm>
#include <bit>
#include <cmath>
#include <cstdio>
#include <cstring>

#include "goldcrest_utils.h"
#include "goldcrest_vm.h"

// The most names a symbol table has without a hash table.
static constexpr int SMALL_SYMBOL_TABLE = 8;

void SymbolTable::addSlot(int symbol)
{
  const uint32_t mask = slots_.count - 1;
  uint32_t slot = data[symbol]->hash & mask;
  while (slots_[slot] != -1) slot = (slot + 1) & mask;

  slots_[slot] = symbol;
}

int SymbolTable::add(std::string_view name)
{
  ObjString* string = ObjString::create(vm, name);

  Root stringRoot(vm, string);
  write(string);

  const int symbol = count - 1;
  if (count <= SMALL_SYMBOL_TABLE) return symbol;

  // At most half of the slots are in use.
  if (count * 2 <= slots_.count)
  {
    addSlot(symbol);
    return symbol;
  }

  const int numSlots = std::bit_ceil(static_cast<unsigned>(count * 2));
  slots_.fill(-1, numSlots - slots_.count);
  std::ranges::fill(slots_, -1);
  for (int i = 0; i < count; i++) addSlot(i);

  return symbol;
}

int SymbolTable::ensure(std::string_view name)
{
  const int existing = find(name);
  return existing != -1 ? existing : add(name);
}

int SymbolTable::find(std::string_view name) const
{
  if (slots_.count == 0)
  {
    for (int i = 0; i < count; i++)
    {
      if (data[i]->text() == name) return i;
    }

    return -1;
  }

  const uint32_t hash = ObjString::hashOf(name);
  const uint32_t mask = slots_.count - 1;
  for (uint32_t slot = hash & mask; slots_[slot] != -1; slot = (slot + 1) & mask)
  {
    const int symbol = slots_[slot];
    const ObjString* other = data[symbol];
    if (other->hash == hash && other->text() == name) return symbol;
  }

  return -1;
}

void SymbolTable::mark() const
{
  for (ObjString* name : *this) vm->mark(name);

  // Keep track of how much memory is still in use.
  vm->bytesAllocated += capacity * sizeof(ObjString*);
  vm->bytesAllocated += slots_.capacity * sizeof(int);
}

std::string_view numberText(double number, std::span<char> buffer)
{
  // Edge case: If the value is NaN or infinity, different versions of libc
  // produce different outputs (some will format it signed and some won't). To
  // get reliable output, handle it ourselves.
  if (std::isnan(number)) return "nan";
  if (std::isinf(number)) return number > 0.0 ? "infinity" : "-infinity";

  const int length = snprintf(buffer.data(), buffer.size(), "%.14g", number);
  return {buffer.data(), static_cast<size_t>(length)};
}

int utf8::encodedSize(int codePoint)
{
  ASSERT(codePoint >= 0, "Cannot encode a negative codePoint.");

  if (codePoint <= 0x7f) return 1;
  if (codePoint <= 0x7ff) return 2;
  if (codePoint <= 0xffff) return 3;
  if (codePoint <= 0x10ffff) return 4;
  return 0;
}

int utf8::encode(int codePoint, uint8_t* bytes)
{
  if (codePoint <= 0x7f)
  {
    // Single byte (i.e. fits in ASCII).
    *bytes = codePoint & 0x7f;
    return 1;
  }
  else if (codePoint <= 0x7ff)
  {
    // Two byte sequence: 110xxxxx 10xxxxxx.
    *bytes = 0xc0 | ((codePoint & 0x7c0) >> 6);
    bytes++;
    *bytes = 0x80 | (codePoint & 0x3f);
    return 2;
  }
  else if (codePoint <= 0xffff)
  {
    // Three byte sequence: 1110xxxx 10xxxxxx 10xxxxxx.
    *bytes = 0xe0 | ((codePoint & 0xf000) >> 12);
    bytes++;
    *bytes = 0x80 | ((codePoint & 0xfc0) >> 6);
    bytes++;
    *bytes = 0x80 | (codePoint & 0x3f);
    return 3;
  }
  else if (codePoint <= 0x10ffff)
  {
    // Four byte sequence: 11110xxx 10xxxxxx 10xxxxxx 10xxxxxx.
    *bytes = 0xf0 | ((codePoint & 0x1c0000) >> 18);
    bytes++;
    *bytes = 0x80 | ((codePoint & 0x3f000) >> 12);
    bytes++;
    *bytes = 0x80 | ((codePoint & 0xfc0) >> 6);
    bytes++;
    *bytes = 0x80 | (codePoint & 0x3f);
    return 4;
  }

  // Invalid Unicode codePoint. See: http://tools.ietf.org/html/rfc3629
  UNREACHABLE();
  return 0;
}

int utf8::decode(const uint8_t* bytes, uint32_t length)
{
  // Single byte (i.e. fits in ASCII).
  if (*bytes <= 0x7f) return *bytes;

  const int size = sequenceSize(*bytes);
  int value;
  uint32_t remainingBytes;
  if ((*bytes & 0xe0) == 0xc0)
  {
    // Two byte sequence: 110xxxxx 10xxxxxx.
    value = *bytes & 0x1f;
    remainingBytes = 1;
  }
  else if ((*bytes & 0xf0) == 0xe0)
  {
    // Three byte sequence: 1110xxxx	 10xxxxxx 10xxxxxx.
    value = *bytes & 0x0f;
    remainingBytes = 2;
  }
  else if ((*bytes & 0xf8) == 0xf0)
  {
    // Four byte sequence: 11110xxx 10xxxxxx 10xxxxxx 10xxxxxx.
    value = *bytes & 0x07;
    remainingBytes = 3;
  }
  else
  {
    // Invalid UTF-8 sequence.
    return -1;
  }

  // Don't read past the end of the buffer on truncated UTF-8.
  if (remainingBytes > length - 1) return -1;

  while (remainingBytes > 0)
  {
    bytes++;
    remainingBytes--;

    // Remaining bytes must be of form 10xxxxxx.
    if ((*bytes & 0xc0) != 0x80) return -1;

    value = value << 6 | (*bytes & 0x3f);
  }

  // A code point has only one way to be written, and there are none after the
  // last.
  return value <= 0x10ffff && encodedSize(value) == size ? value : -1;
}

int utf8::sequenceSize(uint8_t byte)
{
  // If the byte starts with 10xxxxx, it's the middle of a UTF-8 sequence, so
  // don't count it at all.
  if ((byte & 0xc0) == 0x80) return 0;

  // The first byte's high bits tell us how many bytes are in the UTF-8
  // sequence.
  if ((byte & 0xf8) == 0xf0) return 4;
  if ((byte & 0xf0) == 0xe0) return 3;
  if ((byte & 0xe0) == 0xc0) return 2;
  return 1;
}
