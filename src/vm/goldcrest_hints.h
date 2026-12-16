#ifndef goldcrest_hints_h
#define goldcrest_hints_h

#include <climits>
#include <format>
#include <string_view>
#include <utility>

#include "goldcrest_value.h"

// What an error message adds about a name that does not exist: the one that was
// probably meant, or where it is.
//
// A script may well cause such errors and catch them, so none of this allocates.

// A piece of text on the stack, cut to what there is room for.
template <size_t kSize>
class FixedText
{
public:
  FixedText() = default;

  template <typename... Args>
  explicit FixedText(std::format_string<Args...> format, Args&&... args)
  {
    append(format, std::forward<Args>(args)...);
  }

  template <typename... Args>
  void append(std::format_string<Args...> format, Args&&... args)
  {
    char* end = text_ + length_;
    length_ += std::format_to_n(end, kSize - 1 - length_, format,
                                std::forward<Args>(args)...).out - end;
    text_[length_] = '\0';
  }

  const char* c_str() const { return text_; }
  std::string_view text() const { return {text_, length_}; }

private:
  char text_[kSize] = "";
  size_t length_ = 0;
};

// Finds the name that [wanted] is most likely a misspelling of, among those it
// is offered: with a letter or a few wrong, missing, added or swapped with the
// next one, depending on the length. Letters in the wrong case do not count.
class NearestName
{
public:
  explicit NearestName(std::string_view wanted);

  // Of names that are equally near, the one with the lowest [penalty] wins, then
  // the first.
  //
  // A name that ends with "_" is private by convention. It is skipped, unless
  // [wanted] ends with one too.
  void offer(std::string_view name, int penalty = 0);

  // The same for a variable. One like "window" is not what "Window" should have
  // been: that is the class in `var window = Window.new()`, not imported.
  void offerVariable(std::string_view name);

  // Empty if no name was near enough.
  std::string_view name() const { return best_; }

private:
  std::string_view wanted_;
  std::string_view best_;
  int maxDistance_;
  int distance_ = INT_MAX;
  int penalty_ = 0;
};

using Hint = FixedText<512>;

// For a method with [signature] that [classObj] does not have, called on
// [receiver]. Empty, or a space and a sentence.
Hint goldcrestMethodHint(GoldcrestVM* vm, ObjClass* classObj, Value receiver,
                       std::string_view signature);

// For a variable called [name] that [module] does not have.
//
// While the module is compiled, [local] is the name of a local variable near to
// it, if there is one, and [numExisting] how many variables the module had
// before: among the later ones, a number stands for one that is not defined.
Hint goldcrestVariableHint(GoldcrestVM* vm, ObjModule* module,
                         std::string_view name, std::string_view local = {},
                         int numExisting = INT_MAX);

#endif
