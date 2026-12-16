#include "./api_tests.h"

#include <string>

static const char* testName = nullptr;

goldcrest::ForeignMethod APITest_bindForeignMethod(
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
    if (const goldcrest::ForeignMethod method = bind(fullName)) return method;
  }

  fprintf(stderr, "Unknown foreign method '%s' for test '%s'\n",
          fullName.c_str(), testName);
  exit(1);
}

goldcrest::ForeignClass APITest_bindForeignClass(
    std::string_view module, std::string_view className)
{
  if (!module.starts_with("./test/")) return {};

  for (const auto bind : {foreignClassBindClass,
                          resetStackAfterForeignConstructBindClass,
                          slotsBindClass})
  {
    const goldcrest::ForeignClass methods = bind(className);
    if (methods.allocate != nullptr) return methods;
  }

  fprintf(stderr, "Unknown foreign class '%s' for test '%s'\n",
          std::string(className).c_str(), testName);
  exit(1);
}

int APITest_Run(goldcrest::Vm& vm, const char* inTestName)
{
  testName = inTestName;
  if (strstr(inTestName, "/call.crest") != nullptr)
  {
    return callRunTests(vm);
  }
  else if (strstr(inTestName, "/call_calls_foreign.crest") != nullptr)
  {
    return callCallsForeignRunTests(vm);
  }
  else if (strstr(inTestName, "/call_goldcrest_call_root.crest") != nullptr)
  {
    return callGoldcrestCallRootRunTests(vm);
  }
  else if (strstr(inTestName, "/reset_stack_after_call_abort.crest") != nullptr)
  {
    return resetStackAfterCallAbortRunTests(vm);
  }
  else if (strstr(inTestName, "/reset_stack_after_foreign_construct.crest") != nullptr)
  {
    return resetStackAfterForeignConstructRunTests(vm);
  }

  return 0;
}
