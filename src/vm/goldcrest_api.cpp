// What is not a template in goldcrest.hpp: the Vm, from the host's side.

#include "goldcrest.hpp"

#include <cstdlib>

#include "goldcrest_primitive.h"
#include "goldcrest_vm.h"

namespace goldcrest
{

// The behavior of realloc() when the size is 0 is implementation defined. It
// may return a non-nullptr pointer which must not be dereferenced but nevertheless
// should be freed. To prevent that, we avoid calling realloc() with a zero
// size.
static void* defaultReallocate(void* memory, size_t newSize, void* _)
{
  if (newSize == 0)
  {
    free(memory);
    return nullptr;
  }

  return realloc(memory, newSize);
}

Vm::Vm(Options options)
{
  if (options.reallocate == nullptr) options.reallocate = defaultReallocate;

  void* memory = options.reallocate(nullptr, sizeof(GoldcrestVM), options.host);
  vm_.reset(new (memory) GoldcrestVM(*this, std::move(options)));
}

void Vm::Free::operator()(GoldcrestVM* vm) const
{
  const auto reallocate = vm->options.reallocate;
  void* host = vm->options.host;
  std::destroy_at(vm);
  reallocate(vm, 0, host);
}

void* Vm::hostObject() const { return vm_->options.host; }

void Vm::collectGarbage() { vm_->collectGarbage(); }

// Running code ----------------------------------------------------------------

Result Vm::interpret(std::string_view module, CString source)
{
  restartClock();
  return vm_->interpret(Value(ObjString::create(vm_.get(), module)), source);
}

Handle Vm::method(std::string_view signature)
{
  ASSERT(!signature.empty(), "Signature cannot be empty.");

  // Count the number parameters the method expects: those in the parentheses at
  // the end and those of a subscript.
  std::string_view parameters;
  if (signature.ends_with(')'))
  {
    parameters = signature.substr(signature.rfind('('));
  }
  int numParams = std::ranges::count(parameters, '_');

  if (signature.starts_with('['))
  {
    numParams += std::ranges::count(
        signature.substr(0, signature.find(']')), '_');
  }

  // Add the signatue to the method table.
  const int symbol = vm_->methodSymbol(signature);
  ASSERT(symbol <= MAX_METHODS, "Method limit reached.");

  // Create a little stub function that assumes the arguments are on the stack
  // and calls the method.
  ObjFn* fn = ObjFn::create(vm_.get(), nullptr, numParams + 1);

  // Wrap the function in a closure and then in a handle. Do this here so it
  // doesn't get collected as we fill it in.
  Handle handle(vm_->makeHandle(Value(fn)), {this});
  handle->value = Value(ObjClosure::create(vm_.get(), fn));

  fn->code.write(CODE_CALL_0 + numParams);
  fn->code.write((symbol >> 8) & 0xff);
  fn->code.write(symbol & 0xff);
  fn->code.write(CODE_RETURN);
  fn->code.write(CODE_END);
  fn->debug->sourceLines.fill(0, 5);
  fn->setName(signature);

  return handle;
}

Result Vm::call(const Handle& method)
{
  ASSERT(method != nullptr, "Method cannot be NULL.");
  ASSERT(method->value.is<ObjClosure>(), "Method must be a method handle.");
  ASSERT(vm_->fiber != nullptr, "Must set up arguments for call first.");
  ASSERT(vm_->apiStack != nullptr, "Must set up arguments for call first.");
  ASSERT(vm_->fiber->numFrames == 0, "Can not call from a foreign method.");

  ObjClosure* closure = method->value.as<ObjClosure>();

  ASSERT(vm_->fiber->stackSize() >= closure->fn->maxSlots,
         "Stack must have enough arguments for method.");

  // Clear the API stack. Now that the interpreter has control, we no longer need
  // it. We use this being non-null to tell if re-entrant calls to foreign
  // methods are happening, so it's important to clear it out now so that the
  // method can call foreign ones.
  vm_->apiStack = nullptr;

  // Discard any extra temporary slots. We take for granted that the stub
  // function has exactly one slot for each argument.
  vm_->fiber->stackTop = &vm_->fiber->stack[closure->fn->maxSlots];

  vm_->fiber->call(closure, 0);

  // Reading the clock takes a while next to a short call.
  if (vm_->options.interrupt) restartClock();
  const Result result = vm_->run(vm_->fiber);

  // If the call didn't abort, then set up the API stack to point to the
  // beginning of the stack so the host can access the call's return value.
  if (vm_->fiber != nullptr) vm_->apiStack = vm_->fiber->stack.get();

  return result;
}

void ReleaseHandle::operator()(GoldcrestHandle* handle) const
{
  vm->internals()->releaseHandle(handle);
}

// Modules ---------------------------------------------------------------------

// The module called [name], or nullptr.
static ObjModule* findModule(GoldcrestVM* vm, std::string_view name)
{
  return vm->findModule(Value(ObjString::create(vm, name)));
}

bool Vm::hasModule(std::string_view module) const
{
  return findModule(vm_.get(), module) != nullptr;
}

bool Vm::hasVariable(std::string_view module, std::string_view name) const
{
  const ObjModule* found = findModule(vm_.get(), module);
  return found != nullptr && found->variableNames.find(name) != -1;
}

void Vm::getVariable(std::string_view module, std::string_view name, int slot)
{
  const ObjModule* found = findModule(vm_.get(), module);
  ASSERT(found != nullptr, "Could not find module.");
  ASSERT(found->variableNames.find(name) != -1, "Could not find variable.");

  vm_->slot(slot) = found->variable(name);
}

Handle Vm::variable(std::string_view module, std::string_view name)
{
  ensureSlots(1);
  getVariable(module, name, 0);
  return getHandle(0);
}

// Slots -----------------------------------------------------------------------

int Vm::slotCount() const { return vm_->slotCount(); }

void Vm::ensureSlots(int count)
{
  // If we don't have a fiber accessible, create one for the API to use.
  if (vm_->apiStack == nullptr)
  {
    vm_->fiber = ObjFiber::create(vm_.get(), nullptr);
    vm_->apiStack = vm_->fiber->stack.get();
  }

  if (slotCount() >= count) return;

  // Grow the stack if needed.
  ObjFiber* fiber = vm_->fiber;
  const int used = static_cast<int>(vm_->apiStack - fiber->stack.get());
  fiber->ensureStack(used + count);

  // The garbage collector looks at every slot, so the new ones need a value.
  Value* stackTop = vm_->apiStack + count;
  while (fiber->stackTop < stackTop) *fiber->stackTop++ = NULL_VAL;
}

Type Vm::type(int slot) const
{
  const Value value = vm_->slot(slot);
  if (value.isBool()) return Type::Bool;
  if (value.isNum()) return Type::Num;
  if (value.is<ObjForeign>()) return Type::Foreign;
  if (value.is<ObjList>()) return Type::List;
  if (value.is<ObjMap>()) return Type::Map;
  if (value.isNull()) return Type::Null;
  if (value.is<ObjString>()) return Type::String;

  return Type::Unknown;
}

bool Vm::getBool(int slot) const
{
  ASSERT(vm_->slot(slot).isBool(), "Slot must hold a bool.");
  return vm_->slot(slot).asBool();
}

double Vm::getNum(int slot) const
{
  ASSERT(vm_->slot(slot).isNum(), "Slot must hold a number.");
  return vm_->slot(slot).asNum();
}

std::string_view Vm::getString(int slot) const
{
  return vm_->slotAs<ObjString>(slot)->text();
}

Handle Vm::getHandle(int slot)
{
  return Handle(vm_->makeHandle(vm_->slot(slot)), {this});
}

void Vm::setNull(int slot) { vm_->slot(slot) = NULL_VAL; }
void Vm::setBool(int slot, bool value) { vm_->slot(slot) = Value(value); }
void Vm::setNum(int slot, double value) { vm_->slot(slot) = Value(value); }

void Vm::setString(int slot, std::string_view value)
{
  vm_->slot(slot) = Value(ObjString::create(vm_.get(), value));
}

void Vm::setHandle(int slot, const Handle& value)
{
  ASSERT(value != nullptr, "Handle cannot be NULL.");
  vm_->slot(slot) = value->value;
}

void Vm::abortFiber(int slot) { vm_->fiber->error = vm_->slot(slot); }

void* Vm::setNewForeign(int slot, int classSlot, std::size_t size)
{
  ObjClass* classObj = vm_->slotAs<ObjClass>(classSlot);
  ASSERT(classObj->numFields == -1, "Class must be a foreign class.");

  ObjForeign* foreign = ObjForeign::create(vm_.get(), classObj, size);
  vm_->slot(slot) = Value(foreign);

  return foreign->data;
}

void* Vm::foreignData(int slot) const
{
  return vm_->slotAs<ObjForeign>(slot)->data;
}

// Lists -----------------------------------------------------------------------

void Vm::setNewList(int slot)
{
  vm_->slot(slot) = Value(ObjList::create(vm_.get()));
}

int Vm::listCount(int slot) const
{
  return vm_->slotAs<ObjList>(slot)->elements.count;
}

// Element [index] of [list]. Negative indexes count from the end.
static Value& elementAt(ObjList* list, int index)
{
  if (index < 0) index += list->elements.count;
  ASSERT(index >= 0 && index < list->elements.count, "Index out of bounds.");

  return list->elements[index];
}

void Vm::getListElement(int listSlot, int index, int elementSlot)
{
  vm_->slot(elementSlot) = elementAt(vm_->slotAs<ObjList>(listSlot), index);
}

void Vm::setListElement(int listSlot, int index, int elementSlot)
{
  elementAt(vm_->slotAs<ObjList>(listSlot), index) = vm_->slot(elementSlot);
}

void Vm::insertInList(int listSlot, int index, int elementSlot)
{
  ObjList* list = vm_->slotAs<ObjList>(listSlot);

  // Negative indices count from the end. Inserting is allowed 1 past the end.
  if (index < 0) index = list->elements.count + 1 + index;
  ASSERT(index >= 0 && index <= list->elements.count, "Index out of bounds.");

  list->insert(index, vm_->slot(elementSlot));
}

// Maps ------------------------------------------------------------------------

void Vm::setNewMap(int slot)
{
  vm_->slot(slot) = Value(ObjMap::create(vm_.get()));
}

int Vm::mapCount(int slot) const { return vm_->slotAs<ObjMap>(slot)->count; }

bool Vm::mapContainsKey(int mapSlot, int keySlot)
{
  const ObjMap* map = vm_->slotAs<ObjMap>(mapSlot);
  const Value key = vm_->slot(keySlot);
  return validateKey(vm_.get(), key) && !map->get(key).isUndefined();
}

void Vm::getMapValue(int mapSlot, int keySlot, int valueSlot)
{
  const ObjMap* map = vm_->slotAs<ObjMap>(mapSlot);
  const Value key = vm_->slot(keySlot);
  if (!validateKey(vm_.get(), key)) return;

  const Value value = map->get(key);
  vm_->slot(valueSlot) = value.isUndefined() ? NULL_VAL : value;
}

void Vm::setMapValue(int mapSlot, int keySlot, int valueSlot)
{
  ObjMap* map = vm_->slotAs<ObjMap>(mapSlot);
  const Value key = vm_->slot(keySlot);
  if (validateKey(vm_.get(), key)) map->set(key, vm_->slot(valueSlot));
}

void Vm::removeMapValue(int mapSlot, int keySlot, int removedSlot)
{
  ObjMap* map = vm_->slotAs<ObjMap>(mapSlot);
  const Value key = vm_->slot(keySlot);
  if (validateKey(vm_.get(), key)) vm_->slot(removedSlot) = map->remove(key);
}

// Where the script is ---------------------------------------------------------

int Vm::frameCount() const
{
  return vm_->fiber == nullptr ? 0 : vm_->fiber->numFrames;
}

std::optional<Frame> Vm::frame(int index) const { return vm_->frame(index); }

}  // namespace goldcrest
