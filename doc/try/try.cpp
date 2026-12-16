// Goldcrest for the page to try it in the browser, doc/site/try.
//
//     emcmake cmake -S . -B build/web -DCMAKE_BUILD_TYPE=Release
//     cmake --build build/web
//
// This writes doc/site/static/goldcrest_try.js, which is in the repository, so
// that building the site doesn't take Emscripten. Do it again when the VM has
// changed.

#include <algorithm>
#include <chrono>
#include <optional>
#include <string>
#include <string_view>

#include <emscripten.h>

#include "goldcrest.hpp"

// The page doesn't react while a script runs, so one that takes longer is stopped.
static constexpr auto kMaxTime = std::chrono::seconds(3);

// A page with more text than this gets slow.
static constexpr std::size_t kMaxOutput = 100'000;

static std::string output;
static std::string errors;

static void addError(const goldcrest::Error& error)
{
  const std::string where = "[" + std::string(error.module) + " line " +
                            std::to_string(error.line) + "] ";
  switch (error.type)
  {
    case goldcrest::ErrorType::Compile: errors += where; break;
    case goldcrest::ErrorType::Runtime: break;
    case goldcrest::ErrorType::StackTrace: errors += where + "in "; break;
  }
  errors += error.message;
  errors += "\n";
}

extern "C"
{

// Runs [source] in a new VM. Returns "compile" or "runtime" for what kind of error
// it ended with, or "".
EMSCRIPTEN_KEEPALIVE const char* tryRun(const char* source)
{
  output.clear();
  errors.clear();

  goldcrest::Options options;
  options.error = addError;
  options.write = [](std::string_view text)
  {
    const std::size_t start = output.size();
    output += text.substr(0, kMaxOutput - start);

    // The page gets the output as a C string.
    std::replace(output.begin() + start, output.end(), '\0', ' ');
  };
  options.interrupt = [](goldcrest::Clock::duration running)
      -> std::optional<std::string>
  {
    if (output.size() >= kMaxOutput) return "Stopped: that is a lot of output.";
    if (running > kMaxTime) return "Stopped after 3 seconds.";
    return std::nullopt;
  };

  goldcrest::Vm vm(options);
  const goldcrest::Result result = vm.interpret("main", source);
  if (result) return "";
  return result.error() == goldcrest::Failure::Compile ? "compile" : "runtime";
}

EMSCRIPTEN_KEEPALIVE const char* tryOutput() { return output.c_str(); }
EMSCRIPTEN_KEEPALIVE const char* tryErrors() { return errors.c_str(); }

}
