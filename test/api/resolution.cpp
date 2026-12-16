#include <algorithm>
#include <cstdio>
#include <optional>
#include <string>

#include "resolution.h"

static void printText(std::string_view text)
{
  fwrite(text.data(), 1, text.size(), stdout);
}

static void reportError(const wren::Error& error)
{
  if (error.type != wren::ErrorType::Runtime) return;
  printf("%s\n", std::string(error.message).c_str());
}

static std::optional<std::string> loadModule(std::string_view module)
{
  printf("loading %s\n", std::string(module).c_str());

  if (module == "main/baz/bang") return "import \"foo|bar\"";
  return "System.print(\"ok\")";
}

static void runTestVM(wren::Vm& vm, wren::Options options, const char* source)
{
  options.write = printText;
  options.error = reportError;
  options.load = loadModule;

  wren::Vm otherVM(std::move(options));

  // We should be able to execute code.
  vm.set(0, otherVM.interpret("main", source) ? "success" : "error");
}

static void noResolver(wren::Vm& vm)
{
  // Should default to no resolution function.
  wren::Options options;
  if (options.resolve)
  {
    vm.set(0, "Did not have null resolve function.");
    return;
  }

  runTestVM(vm, options, "import \"foo/bar\"");
}

static std::optional<std::string> resolveToNull(std::string_view importer,
                                                std::string_view name)
{
  return std::nullopt;
}

static void returnsNull(wren::Vm& vm)
{
  wren::Options options;
  options.resolve = resolveToNull;
  runTestVM(vm, options, "import \"foo/bar\"");
}

static std::optional<std::string> resolveChange(std::string_view importer,
                                                std::string_view name)
{
  std::string result = std::string(importer) + "/" + std::string(name);
  std::ranges::replace(result, '|', '/');
  return result;
}

static void runWithChange(wren::Vm& vm, const char* source)
{
  wren::Options options;
  options.resolve = resolveChange;
  runTestVM(vm, options, source);
}

static void changesString(wren::Vm& vm)
{
  runWithChange(vm, "import \"foo|bar\"");
}

static void shared(wren::Vm& vm)
{
  runWithChange(vm, "import \"foo|bar\"\nimport \"foo/bar\"");
}

static void importer(wren::Vm& vm)
{
  runWithChange(vm, "import \"baz|bang\"");
}

wren::ForeignMethod resolutionBindMethod(std::string_view signature)
{
  if (signature == "static Resolution.noResolver()") return noResolver;
  if (signature == "static Resolution.returnsNull()") return returnsNull;
  if (signature == "static Resolution.changesString()") return changesString;
  if (signature == "static Resolution.shared()") return shared;
  if (signature == "static Resolution.importer()") return importer;

  return nullptr;
}
