#include "goldcrest_heap.h"

Heap::~Heap()
{
  ASSERT(largeCount_ == 0, "The objects have to be destroyed first.");
  trimSpare(0);
  reallocate(large_, 0);
}

Obj* Heap::allocateLarge(size_t size)
{
  if (largeCount_ == largeCapacity_)
  {
    largeCapacity_ = std::max<size_t>(16, largeCapacity_ * 2);
    large_ = static_cast<Obj**>(reallocate(large_,
                                           largeCapacity_ * sizeof(Obj*)));
  }

  Obj* obj = static_cast<Obj*>(reallocate(nullptr, size));
  large_[largeCount_++] = obj;
  return obj;
}

void Heap::addBlock(Cells& cells)
{
  if (cells.size == 0) cells.size = (&cells - cells_.data() + 1) * CELL_STEP;

  Block* block = spare_;
  if (block != nullptr)
  {
    spare_ = block->next;
    spareCount_--;
  }
  else
  {
    block = static_cast<Block*>(reallocate(nullptr, BLOCK_SIZE));
  }

  block->next = cells.blocks;
  cells.blocks = block;

  for (size_t i = cells.perBlock(); i-- > 0;)
  {
    cells.free = new (cells.at(block, i)) FreeCell(cells.free);
  }
}

void Heap::trimSpare(size_t bytes)
{
  while (spareCount_ * BLOCK_SIZE > bytes)
  {
    Block* block = spare_;
    spare_ = block->next;
    spareCount_--;
    reallocate(block, 0);
  }
}
