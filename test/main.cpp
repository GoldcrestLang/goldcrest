#include "./test.h"
#include "./api/api_tests.h"

#include <cstdio>
#include <cstring>

//This is a simple test runner that serves one purpose:
//To run the language level tests and benchmarks for Wren.
//It is not a general purpose vm or REPL.
//See wren-cli if you're looking for that.

static wren::Options optionsFor(bool isAPITest)
{
  wren::Options options;
  options.resolve = resolveModule;
  options.load = readModule;
  options.write = writeText;
  options.error = reportError;

  if(isAPITest) {
    options.foreignClass = APITest_bindForeignClass;
    options.foreignMethod = APITest_bindForeignMethod;
  }

  // Since we're running in a standalone process, be generous with memory.
  options.initialHeapSize = 1024 * 1024 * 100;
  return options;
}

int main(int argc, const char* argv[]) {

  int handled = handle_args(argc, argv);
  if(handled != 0) return handled;

  const char* testName = argv[1];
  bool isAPITest = isModuleAnAPITest(testName);

  wren::Vm vm(optionsFor(isAPITest));
  const wren::Result result = runFile(vm, testName);

  int exitCode = 0;
  if(isAPITest) {
    exitCode = APITest_Run(vm, testName);
  }

  if (!result) {
    return result.error() == wren::Failure::Compile ? WREN_EX_DATAERR
                                                    : WREN_EX_SOFTWARE;
  }
  return exitCode;
}
