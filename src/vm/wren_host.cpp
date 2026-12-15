// What is not a template in wren.hpp: the Vm and the callbacks of the C API that
// it answers with its Options.

#include "wren.hpp"

#include <cstring>

namespace wren
{

using detail::State;

static void write(WrenVM* vm, const char* text)
{
  State::of(vm).options.write(text);
}

static void error(WrenVM* vm, WrenErrorType type, const char* module, int line,
                  const char* message)
{
  State::of(vm).options.error(
      {type, module == nullptr ? std::string_view() : module, line, message});
}

static WrenLoadModuleResult load(WrenVM* vm, const char* name)
{
  WrenLoadModuleResult result = {};
  std::optional<std::string> source = State::of(vm).options.load(name);
  if (!source) return result;

  // Wren hands it back when it has compiled the module.
  auto* kept = new std::string(*std::move(source));
  result.source = kept->c_str();
  result.userData = kept;
  result.onComplete = [](WrenVM*, const char*, WrenLoadModuleResult done)
  {
    delete static_cast<std::string*>(done.userData);
  };
  return result;
}

static const char* interrupt(WrenVM* vm)
{
  State& state = State::of(vm);
  auto message = state.options.interrupt(Clock::now() - state.began);
  if (!message) return nullptr;

  state.interruption = *std::move(message);
  return state.interruption.c_str();
}

static WrenForeignMethodFn bindMethod(WrenVM* vm, const char* module,
                                      const char* className, bool isStatic,
                                      const char* signature)
{
  if (!isStatic) return nullptr;

  for (const State::Class& bound : State::of(vm).classes)
  {
    if (bound.module != module || bound.name != className) continue;
    for (const Binding& method : bound.methods)
    {
      if (std::strcmp(method.signature, signature) == 0) return method.fn;
    }
  }
  return nullptr;
}

Vm::Vm(Options options)
  : state_(new State{std::move(options)})
{
  const Options& given = state_->options;
  WrenConfiguration configuration = given.configuration;
  configuration.userData = state_.get();
  configuration.writeFn = given.write ? write : nullptr;
  configuration.errorFn = given.error ? error : nullptr;
  configuration.loadModuleFn = given.load ? load : nullptr;
  configuration.interruptFn = given.interrupt ? interrupt : nullptr;
  configuration.bindForeignMethodFn = bindMethod;
  vm_.reset(wrenNewVM(&configuration));
}

void Vm::bind(std::string module, std::string className,
              std::span<const Binding> methods)
{
  state_->classes.push_back({std::move(module), std::move(className), methods});
}

bool Vm::interpret(CString module, CString source)
{
  restartClock();
  return wrenInterpret(get(), module, source) == WREN_RESULT_SUCCESS;
}

bool Vm::hasVariable(CString module, CString name) const
{
  return wrenHasModule(get(), module) && wrenHasVariable(get(), module, name);
}

Handle Vm::variable(CString module, CString name)
{
  wrenEnsureSlots(get(), 1);
  wrenGetVariable(get(), module, name, 0);
  return wren::get<Handle>(get(), 0);
}

Handle Vm::method(CString signature)
{
  return Handle(wrenMakeCallHandle(get(), signature), {get()});
}

}  // namespace wren
