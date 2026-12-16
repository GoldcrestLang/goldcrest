#include "./api_tests.h"

#include <string>

static const char* testName = nullptr;

wren::ForeignMethod APITest_bindForeignMethod(
    std::string_view module, std::string_view className,
    bool isStatic, std::string_view signature)
{
  if (!module.starts_with("./test/")) return nullptr;

  // For convenience, concatenate all of the method qualifiers into a single
  // signature string.
  std::string fullName = isStatic ? "static " : "";
  fullName += className;
  fullName += ".";
  fullName += signature;

  for (const auto bind : {
           benchmarkBindMethod,
           callCallsForeignBindMethod,
           errorBindMethod,
           getVariableBindMethod,
           foreignClassBindMethod,
           handleBindMethod,
           listsBindMethod,
           mapsBindMethod,
           newVMBindMethod,
           resolutionBindMethod,
           slotsBindMethod,
           userDataBindMethod})
  {
    if (const wren::ForeignMethod method = bind(fullName)) return method;
  }

  fprintf(stderr, "Unknown foreign method '%s' for test '%s'\n",
          fullName.c_str(), testName);
  exit(1);
}

wren::ForeignClass APITest_bindForeignClass(
    std::string_view module, std::string_view className)
{
  if (!module.starts_with("./test/")) return {};

  for (const auto bind : {foreignClassBindClass,
                          resetStackAfterForeignConstructBindClass,
                          slotsBindClass})
  {
    const wren::ForeignClass methods = bind(className);
    if (methods.allocate != nullptr) return methods;
  }

  fprintf(stderr, "Unknown foreign class '%s' for test '%s'\n",
          std::string(className).c_str(), testName);
  exit(1);
}

int APITest_Run(wren::Vm& vm, const char* inTestName)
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
