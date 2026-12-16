#include "wren_opt_meta.h"

#if WREN_OPT_META

#include "wren_vm.h"
#include "wren_opt_meta.wren.inc"

static void compile(wren::Vm& host)
{
  WrenVM* vm = host.internals();
  const char* source = vm->slotAs<ObjString>(1)->value;
  const bool isExpression = host.get<bool>(2);
  const bool printErrors = host.get<bool>(3);

  // TODO: Allow passing in module?
  // Look up the module surrounding the callsite. This is brittle. The -2 walks
  // up the callstack assuming that the meta module has one level of
  // indirection before hitting the user's code. Any change to meta may require
  // this constant to be tweaked.
  const ObjFiber* fiber = vm->fiber;
  const ObjFn* fn = fiber->frames[fiber->numFrames - 2].closure->fn;

  ObjClosure* closure = vm->compileSource(Value(fn->module->name), source,
                                          isExpression, printErrors);
  vm->slot(0) = closure != nullptr ? Value(closure) : NULL_VAL;
}

static void getModuleVariables(wren::Vm& host)
{
  WrenVM* vm = host.internals();

  const ObjModule* module = vm->findModule(vm->slot(1));
  if (module == nullptr)
  {
    host.set(0, nullptr);
    return;
  }

  ObjList* names = ObjList::create(vm, module->variableNames.count);
  for (int i = 0; i < names->elements.count; i++)
  {
    names->elements[i] = Value(module->variableNames[i]);
  }
  vm->slot(0) = Value(names);
}

const char* wrenMetaSource() { return metaModuleSource; }

wren::ForeignMethod wrenMetaForeignMethod(std::string_view signature)
{
  if (signature == "compile_(_,_,_)") return compile;
  if (signature == "getModuleVariables_(_)") return getModuleVariables;

  ASSERT(false, "Unknown method.");
  return nullptr;
}

#endif
