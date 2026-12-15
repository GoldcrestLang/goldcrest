#include <cstring>

#include "new_vm.h"

static void nullConfig(WrenVM* vm)
{
  WrenVM* otherVM = wrenNewVM(nullptr);

  // We should be able to execute code.
  WrenInterpretResult result = wrenInterpret(otherVM, "main", "1 + 2");
  wrenSetSlotBool(vm, 0, result == WREN_RESULT_SUCCESS);

  wrenFreeVM(otherVM);
}

static void multipleInterpretCalls(WrenVM* vm)
{
  WrenVM* otherVM = wrenNewVM(nullptr);
  WrenInterpretResult result;

  bool correct = true;

  // Handles should be valid across calls into Wren code.
  WrenHandle* absMethod = wrenMakeCallHandle(otherVM, "abs");

  result = wrenInterpret(otherVM, "main", "import \"random\" for Random");
  correct = correct && (result == WREN_RESULT_SUCCESS);

  for (int i = 0; i < 5; i++) {
    // Calling `wrenEnsureSlots()` before `wrenInterpret()` should not introduce
    // problems later.
    wrenEnsureSlots(otherVM, 2);

    // Calling a foreign function should succeed.
    result = wrenInterpret(otherVM, "main", "Random.new(12345)");
    correct = correct && (result == WREN_RESULT_SUCCESS);

    wrenEnsureSlots(otherVM, 2);
    wrenSetSlotDouble(otherVM, 0, -i);
    result = wrenCall(otherVM, absMethod);
    correct = correct && (result == WREN_RESULT_SUCCESS);

    double absValue = wrenGetSlotDouble(otherVM, 0);
    correct = correct && (absValue == (double)i);
  }

  wrenSetSlotBool(vm, 0, correct);

  wrenReleaseHandle(otherVM, absMethod);
  wrenFreeVM(otherVM);
}

static int interrupts = 0;
static char lastError[64];

static const char* interruptThird(WrenVM* vm)
{
  return ++interrupts % 3 == 0 ? "Interrupted." : nullptr;
}

static void saveError(WrenVM* vm, WrenErrorType type, const char* module,
                      int line, const char* message)
{
  if (type != WREN_ERROR_RUNTIME) return;
  strncpy(lastError, message, sizeof(lastError) - 1);
}

// Runs [source], which never ends by itself, and checks that the host stops it.
static bool isInterrupted(WrenVM* vm, const char* source)
{
  lastError[0] = '\0';
  return wrenInterpret(vm, "main", source) == WREN_RESULT_RUNTIME_ERROR &&
      strcmp(lastError, "Interrupted.") == 0;
}

static void interrupt(WrenVM* vm)
{
  WrenConfiguration config;
  wrenInitConfiguration(&config);
  bool correct = config.interruptFn == nullptr;

  config.interruptFn = interruptThird;
  config.errorFn = saveError;
  WrenVM* otherVM = wrenNewVM(&config);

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
  correct = correct && wrenInterpret(otherVM, "main",
      "var error = Fiber.new {\n while (true) {}\n }.try()\n"
      "if (error != \"Interrupted.\") Fiber.abort(\"wrong error\")")
      == WREN_RESULT_SUCCESS;

  // The VM is still good afterwards.
  correct = correct &&
      wrenInterpret(otherVM, "main", "1 + 2") == WREN_RESULT_SUCCESS;

  wrenSetSlotBool(vm, 0, correct);
  wrenFreeVM(otherVM);
}

WrenForeignMethodFn newVMBindMethod(const char* signature)
{
  if (strcmp(signature, "static VM.nullConfig()") == 0) return nullConfig;
  if (strcmp(signature, "static VM.multipleInterpretCalls()") == 0) return multipleInterpretCalls;
  if (strcmp(signature, "static VM.interrupt()") == 0) return interrupt;

  return nullptr;
}
