#include "./api_tests.h"

static const char* testName = nullptr;

WrenForeignMethodFn APITest_bindForeignMethod(
    WrenVM* vm, const char* module, const char* className,
    bool isStatic, const char* signature)
{
  if (strncmp(module, "./test/", 7) != 0) return nullptr;

  // For convenience, concatenate all of the method qualifiers into a single
  // signature string.
  char fullName[256];
  fullName[0] = '\0';
  if (isStatic) strcat(fullName, "static ");
  strcat(fullName, className);
  strcat(fullName, ".");
  strcat(fullName, signature);

  WrenForeignMethodFn method = nullptr;

  method = benchmarkBindMethod(fullName);
  if (method != nullptr) return method;

  method = callCallsForeignBindMethod(fullName);
  if (method != nullptr) return method;

  method = errorBindMethod(fullName);
  if (method != nullptr) return method;

  method = getVariableBindMethod(fullName);
  if (method != nullptr) return method;

  method = foreignClassBindMethod(fullName);
  if (method != nullptr) return method;

  method = handleBindMethod(fullName);
  if (method != nullptr) return method;

  method = listsBindMethod(fullName);
  if (method != nullptr) return method;

  method = mapsBindMethod(fullName);
  if (method != nullptr) return method;

  method = newVMBindMethod(fullName);
  if (method != nullptr) return method;

  method = resolutionBindMethod(fullName);
  if (method != nullptr) return method;

  method = slotsBindMethod(fullName);
  if (method != nullptr) return method;

  method = userDataBindMethod(fullName);
  if (method != nullptr) return method;

  fprintf(stderr,
      "Unknown foreign method '%s' for test '%s'\n", fullName, testName);
  exit(1);
  return nullptr;
}

WrenForeignClassMethods APITest_bindForeignClass(
    WrenVM* vm, const char* module, const char* className)
{
  WrenForeignClassMethods methods = { nullptr, nullptr };
  if (strncmp(module, "./test/api", 7) != 0) return methods;

  foreignClassBindClass(className, &methods);
  if (methods.allocate != nullptr) return methods;

  resetStackAfterForeignConstructBindClass(className, &methods);
  if (methods.allocate != nullptr) return methods;

  slotsBindClass(className, &methods);
  if (methods.allocate != nullptr) return methods;

  fprintf(stderr,
          "Unknown foreign class '%s' for test '%s'\n", className, testName);
  exit(1);
  return methods;
}

int APITest_Run(WrenVM* vm, const char* inTestName)
{
  testName = inTestName;
  if (strstr(inTestName, "/call.wren") != nullptr)
  {
    return callRunTests(vm);
  }
  else if (strstr(inTestName, "/call_calls_foreign.wren") != nullptr)
  {
    return callCallsForeignRunTests(vm);
  }
  else if (strstr(inTestName, "/call_wren_call_root.wren") != nullptr)
  {
    return callWrenCallRootRunTests(vm);
  }
  else if (strstr(inTestName, "/reset_stack_after_call_abort.wren") != nullptr)
  {
    return resetStackAfterCallAbortRunTests(vm);
  }
  else if (strstr(inTestName, "/reset_stack_after_foreign_construct.wren") != nullptr)
  {
    return resetStackAfterForeignConstructRunTests(vm);
  }

  return 0;
}
