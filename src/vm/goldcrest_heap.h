#ifndef goldcrest_heap_h
#define goldcrest_heap_h

#include <algorithm>
#include <array>
#include <cstddef>

#include "goldcrest.hpp"
#include "goldcrest_common.h"
#include "goldcrest_value.h"

// The memory of the objects.
//
// Small objects live in blocks, cut into cells of one size. A new object takes a
// free cell, which is a few instructions, and the cells are next to each other,
// so looking at all of them is quick too. Larger objects have an allocation of
// their own each.
//
// What an object keeps outside of itself, like the elements of a list, is not
// here: that comes from goldcrestReallocate().
class Heap
{
public:
  explicit Heap(const goldcrest::Options& options)
    : reallocate_(options.reallocate), host_(options.host) {}

  // All the objects have to be gone by now: see sweep().
  ~Heap();

  Heap(const Heap&) = delete;
  Heap& operator=(const Heap&) = delete;

  // Returns the memory for an object of [size] bytes, which has to be made there
  // before anything else is asked of the heap.
  Obj* allocate(size_t size)
  {
    if (size > MAX_CELL) return allocateLarge(size);

    // A free cell has to fit as well.
    Cells& cells = cells_[(std::max(size, sizeof(FreeCell)) - 1) / CELL_STEP];
    if (cells.free == nullptr) addBlock(cells);

    FreeCell* cell = cells.free;
    cells.free = cell->nextFree;
    return cell;
  }

  // Calls [visit] with every object.
  template <typename Visit>
  void forEach(Visit visit)
  {
    for (Cells& cells : cells_)
    {
      for (Block* block = cells.blocks; block != nullptr; block = block->next)
      {
        for (size_t i = 0; i < cells.perBlock(); i++)
        {
          Obj* obj = cells.at(block, i);
          if (obj->type != ObjType::None) visit(obj);
        }
      }
    }

    for (size_t i = 0; i < largeCount_; i++) visit(large_[i]);
  }

  // Calls [keep] with every object, which destroys the object and returns false
  // if it is to go. Its memory is used again.
  //
  // Blocks with nothing left in them are given back, but for about [spareBytes].
  template <typename Keep>
  void sweep(Keep keep, size_t spareBytes);

private:
  // Cells have sizes that are multiples of this.
  static constexpr size_t CELL_STEP = 16;

  // The largest object that goes in a cell.
  static constexpr size_t MAX_CELL = GOLDCREST_DEBUG_SEPARATE_OBJECTS ? 0 : 256;

  static constexpr size_t BLOCK_SIZE = 16 * 1024;

  // A cell without an object.
  struct FreeCell : Obj
  {
    FreeCell* nextFree;

    explicit FreeCell(FreeCell* nextFree)
      : Obj(ObjType::None), nextFree(nextFree) {}
  };

  // What a block starts with. The cells follow.
  struct alignas(CELL_STEP) Block
  {
    Block* next;
  };

  // The blocks with cells of one size.
  struct Cells
  {
    size_t size = 0;
    Block* blocks = nullptr;
    FreeCell* free = nullptr;

    size_t perBlock() const { return (BLOCK_SIZE - sizeof(Block)) / size; }
    Obj* at(Block* block, size_t index) const
    {
      return reinterpret_cast<Obj*>(reinterpret_cast<std::byte*>(block + 1) +
                                    index * size);
    }
  };

  void* reallocate(void* memory, size_t size)
  {
    return reallocate_(memory, size, host_);
  }

  Obj* allocateLarge(size_t size);
  void addBlock(Cells& cells);

  // Gives blocks without objects back until [bytes] of them are left.
  void trimSpare(size_t bytes);

  // What [goldcrest::Options] had.
  void* (*reallocate_)(void* memory, size_t newSize, void* host);
  void* host_;

  std::array<Cells, MAX_CELL / CELL_STEP> cells_;

  // Blocks without objects, for cells of any size.
  Block* spare_ = nullptr;
  size_t spareCount_ = 0;

  Obj** large_ = nullptr;
  size_t largeCount_ = 0;
  size_t largeCapacity_ = 0;
};

template <typename Keep>
void Heap::sweep(Keep keep, size_t spareBytes)
{
  for (Cells& cells : cells_)
  {
    // The free cells are linked anew, in the order they are in memory.
    FreeCell** lastFree = &cells.free;
    Block** link = &cells.blocks;
    while (Block* block = *link)
    {
      FreeCell** lastFreeBefore = lastFree;
      bool isEmpty = true;
      for (size_t i = 0; i < cells.perBlock(); i++)
      {
        Obj* obj = cells.at(block, i);
        if (obj->type != ObjType::None && keep(obj))
        {
          isEmpty = false;
          continue;
        }

        FreeCell* cell = new (obj) FreeCell(nullptr);
        *lastFree = cell;
        lastFree = &cell->nextFree;
      }

      if (isEmpty)
      {
        lastFree = lastFreeBefore;
        *link = block->next;
        block->next = spare_;
        spare_ = block;
        spareCount_++;
      }
      else
      {
        link = &block->next;
      }
    }
    *lastFree = nullptr;
  }

  size_t kept = 0;
  for (size_t i = 0; i < largeCount_; i++)
  {
    if (keep(large_[i])) large_[kept++] = large_[i];
    else reallocate(large_[i], 0);
  }
  largeCount_ = kept;

  trimSpare(spareBytes);
}

#endif
