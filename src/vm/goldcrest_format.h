#ifndef goldcrest_format_h
#define goldcrest_format_h

#include <optional>
#include <string>
#include <string_view>

// How to write a value into a string: what is between the "%" and the "(" of an
// interpolation, and the argument of "format(_)".
//
//     [align][+][0][width][.precision][type]
//
// It is what std::format has, without fill characters. One thing differs: ".2"
// alone is two decimals, not two significant digits, which are ".2g".
struct Format
{
  enum class Align { None, Left, Right, Center };

  static constexpr int MAX_WIDTH = 999;
  static constexpr int MAX_PRECISION = 99;

  Align align = Align::None;

  // Whether a number that is not negative gets a "+".
  bool plus = false;

  // Whether a number is padded with zeros, after its sign.
  bool zeros = false;

  // The least number of characters.
  int width = 0;

  // The number of decimals, or of digits for 'g', or the most characters of a
  // string. -1 if it is not given.
  int precision = -1;

  // One of "fegxXbo", or 0 if it is not given.
  char type = 0;

  // Whether [c] can be in a format.
  static bool isPart(char c);

  // Returns nullopt if [text] is not a format.
  static std::optional<Format> parse(std::string_view text);

  // Whether a string cannot be written like this.
  bool isForNumbers() const { return plus || zeros || type != 0; }

  // Whether this writes only integers.
  bool isForIntegers() const;

  // [value] has to be an integer if [isForIntegers].
  std::string write(double value) const;
  std::string write(std::string_view text) const;
};

#endif
