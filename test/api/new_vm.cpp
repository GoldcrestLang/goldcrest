#include <optional>
#include <string>

#include "new_vm.h"

static void nullConfig(goldcrest::Vm& vm)
{
  goldcrest::Vm otherVM;

  // We should be able to execute code.
  const goldcrest::Result result = otherVM.interpret("main", "1 + 2");
  vm.set(0, result.has_value());

}

static void multipleInterpretCalls(goldcrest::Vm& vm)
{
  goldcrest::Vm otherVM;
  goldcrest::Result result;

  bool correct = true;

  // Handles should be valid across calls into Goldcrest code.
  const goldcrest::Handle absMethod = otherVM.method("abs");

  result = otherVM.interpret("main", "import \"random\" for Random");
  correct = correct && result.has_value();

  for (int i = 0; i < 5; i++) {
    // Calling `.ensureSlots()` before `.interpret()` should not introduce
    // problems later.
    otherVM.ensureSlots(2);

    // Calling a foreign function should succeed.
    result = otherVM.interpret("main", "Random.new(12345)");
    correct = correct && result.has_value();

    otherVM.ensureSlots(2);
    otherVM.set(0, -i);
    result = otherVM.call(absMethod);
    correct = correct && result.has_value();

    double absValue = otherVM.get<double>(0);
    correct = correct && (absValue == (double)i);
  }

  vm.set(0, correct);
}

static int interrupts = 0;
static std::string lastError;

static std::optional<std::string> interruptThird(
    goldcrest::Clock::duration running)
{
  if (++interrupts % 3 != 0) return std::nullopt;
  return "Interrupted.";
}

static void saveError(const goldcrest::Error& error)
{
  if (error.type == goldcrest::ErrorType::Runtime) lastError = error.message;
}

// Runs [source], which never ends by itself, and checks that the host stops it.
static bool isInterrupted(goldcrest::Vm& vm, const char* source)
{
  lastError.clear();
  return vm.interpret("main", source) ==
             std::unexpected(goldcrest::Failure::Runtime) &&
         lastError == "Interrupted.";
}

static void interrupt(goldcrest::Vm& vm)
{
  goldcrest::Options options;
  bool correct = !options.interrupt;

  options.interrupt = interruptThird;
  options.error = saveError;
  goldcrest::Vm otherVM(options);

  correct = correct && isInterrupted(otherVM, "while (true) {}");
  correct = correct && isInterrupted(otherVM, "Fiber.new {\n while (true) {}\n }.call()");

  // Calls alone, without a loop and without getting deep.
  correct = correct && isInterrupted(otherVM,
      "class A {\n"
      "  static f(n) {\n"
      "    if (n == 0) return 0\n"
      "    return f(n - 1) + f(n - 1)\n"
      "  }\n"
      "}\n"
      "A.f(60)");
  correct = correct && isInterrupted(otherVM,
      "var f\n"
      "f = Fn.new {|n| n == 0 ? 0 : f.call(n - 1) + f.call(n - 1) }\n"
      "f.call(60)");

  // A script can catch it.
  correct = correct && otherVM.interpret("main",
      "var error = Fiber.new {\n while (true) {}\n }.try()\n"
      "if (error != \"Interrupted.\") Fiber.abort(\"wrong error\")").has_value();

  // The VM is still good afterwards.
  correct = correct &&
      otherVM.interpret("main", "1 + 2").has_value();

  vm.set(0, correct);
}

goldcrest::ForeignMethod newVMBindMethod(std::string_view signature)
{
  if (signature == "static VM.nullConfig()") return nullConfig;
  if (signature == "static VM.multipleInterpretCalls()") return multipleInterpretCalls;
  if (signature == "static VM.interrupt()") return interrupt;

  return nullptr;
}
