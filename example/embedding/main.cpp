// A host that runs a script, hands it a C++ function and calls into it.
// For more, see goldcrest.hpp.

#include <cstdio>
#include <string>

#include "goldcrest.hpp"

static std::string greet(std::string_view name)
{
  return "Hello, " + std::string(name) + "!";
}

static constexpr goldcrest::Binding kHost[] = {goldcrest::method<"greet", greet>()};

static constexpr const char* kScript = R"(
class Host {
  foreign static greet(name)
}

class Script {
  static double(n) { n * 2 }
}

System.print(Host.greet("Goldcrest"))
)";

static void report(const goldcrest::Error& error)
{
  const std::string module(error.module);
  const std::string message(error.message);
  switch (error.type)
  {
    case goldcrest::ErrorType::Compile:
      printf("[%s line %d] [Error] %s\n", module.c_str(), error.line,
             message.c_str());
      break;
    case goldcrest::ErrorType::Runtime:
      printf("[Runtime Error] %s\n", message.c_str());
      break;
    case goldcrest::ErrorType::StackTrace:
      printf("[%s line %d] in %s\n", module.c_str(), error.line,
             message.c_str());
      break;
  }
}

int main()
{
  goldcrest::Options options;
  options.write = [](std::string_view text)
  {
    fwrite(text.data(), 1, text.size(), stdout);
  };
  options.error = report;
  options.bind("main", "Host", kHost);

  goldcrest::Vm vm(options);
  if (!vm.interpret("main", kScript)) return 1;

  const goldcrest::Handle script = vm.variable("main", "Script");
  if (!vm.call(script, vm.method("double(_)"), 21)) return 1;
  printf("%g\n", vm.answer<double>().value_or(0.0));
  return 0;
}
