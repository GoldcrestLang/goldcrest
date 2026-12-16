#include <algorithm>
#include <cstdio>
#include <optional>
#include <string>

#include "resolution.h"

static void printText(std::string_view text)
{
  fwrite(text.data(), 1, text.size(), stdout);
}

static void reportError(const goldcrest::Error& error)
{
  if (error.type != goldcrest::ErrorType::Runtime) return;
  printf("%s\n", std::string(error.message).c_str());
}

static std::optional<std::string> loadModule(std::string_view module)
{
  printf("loading %s\n", std::string(module).c_str());

  if (module == "main/baz/bang") return "import \"foo|bar\"";
  return "System.print(\"ok\")";
}

static void runTestVM(goldcrest::Vm& vm, goldcrest::Options options,
                      const char* source)
{
  options.write = printText;
  options.error = reportError;
  options.load = loadModule;

  goldcrest::Vm otherVM(std::move(options));

  // We should be able to execute code.
  vm.set(0, otherVM.interpret("main", source) ? "success" : "error");
}

static void noResolver(goldcrest::Vm& vm)
{
  // Should default to no resolution function.
  goldcrest::Options options;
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

static void returnsNull(goldcrest::Vm& vm)
{
  goldcrest::Options options;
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

static void runWithChange(goldcrest::Vm& vm, const char* source)
{
  goldcrest::Options options;
  options.resolve = resolveChange;
  runTestVM(vm, options, source);
}

static void changesString(goldcrest::Vm& vm)
{
  runWithChange(vm, "import \"foo|bar\"");
}

static void shared(goldcrest::Vm& vm)
{
  runWithChange(vm, "import \"foo|bar\"\nimport \"foo/bar\"");
}

static void importer(goldcrest::Vm& vm)
{
  runWithChange(vm, "import \"baz|bang\"");
}

goldcrest::ForeignMethod resolutionBindMethod(std::string_view signature)
{
  if (signature == "static Resolution.noResolver()") return noResolver;
  if (signature == "static Resolution.returnsNull()") return returnsNull;
  if (signature == "static Resolution.changesString()") return changesString;
  if (signature == "static Resolution.shared()") return shared;
  if (signature == "static Resolution.importer()") return importer;

  return nullptr;
}
