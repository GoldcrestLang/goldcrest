#include "goldcrest_format.h"

#include <array>
#include <charconv>
#include <cmath>
#include <cstdint>

#include "goldcrest_utils.h"

// Takes the number at the start of [text] off it, if that is not over [max].
static std::optional<int> takeNumber(std::string_view& text, int max)
{
  int number = 0;
  const auto [end, error] =
      std::from_chars(text.data(), text.data() + text.size(), number);
  if (error != std::errc() || number > max) return std::nullopt;

  text.remove_prefix(end - text.data());
  return number;
}

static bool take(std::string_view& text, char c)
{
  if (!text.starts_with(c)) return false;
  text.remove_prefix(1);
  return true;
}

// Whether [c] is a continuation byte of UTF-8, so not a character of its own.
static bool isContinuation(char c)
{
  return (static_cast<unsigned char>(c) & 0xc0) == 0x80;
}

// The number of characters in [text]. A byte that is not valid counts as one.
static int countCharacters(std::string_view text)
{
  int count = 0;
  for (char c : text) count += !isContinuation(c);
  return count;
}

// [digits] is without a sign.
static std::string pad(const Format& format, Format::Align otherwise,
                       std::string_view sign, std::string_view digits)
{
  const int padding =
      format.width - static_cast<int>(sign.size()) - countCharacters(digits);

  std::string text(sign);
  text += digits;
  if (padding <= 0) return text;

  switch (format.align == Format::Align::None ? otherwise : format.align)
  {
    case Format::Align::Left:
      return text.append(padding, ' ');
    case Format::Align::Center:
      return text.insert(0, padding / 2, ' ').append(padding - padding / 2, ' ');
    default:
      return text.insert(0, padding, ' ');
  }
}

bool Format::isPart(char c)
{
  return std::string_view("<>^+.0123456789fegxXbo").contains(c);
}

std::optional<Format> Format::parse(std::string_view text)
{
  Format format;

  if (take(text, '<')) format.align = Align::Left;
  else if (take(text, '>')) format.align = Align::Right;
  else if (take(text, '^')) format.align = Align::Center;

  format.plus = take(text, '+');
  format.zeros = take(text, '0');

  if (!text.empty() && text[0] >= '1' && text[0] <= '9')
  {
    const std::optional<int> width = takeNumber(text, MAX_WIDTH);
    if (!width) return std::nullopt;
    format.width = *width;
  }

  if (take(text, '.'))
  {
    const std::optional<int> precision = takeNumber(text, MAX_PRECISION);
    if (!precision || *precision < 0) return std::nullopt;
    format.precision = *precision;
  }

  if (!text.empty() && std::string_view("fegxXbo").contains(text[0]))
  {
    format.type = text[0];
    text.remove_prefix(1);
  }

  if (!text.empty()) return std::nullopt;

  // There is nothing for these to say.
  if (format.isForIntegers() && format.precision != -1) return std::nullopt;
  if (format.zeros && format.width == 0) return std::nullopt;
  return format;
}

bool Format::isForIntegers() const
{
  return type == 'x' || type == 'X' || type == 'b' || type == 'o';
}

std::string Format::write(double value) const
{
  // A negative zero has a sign, like any other number, and NaN has none.
  const std::string_view sign = std::isnan(value)     ? ""
                                : std::signbit(value) ? "-"
                                : plus                ? "+"
                                                      : "";
  const double size = std::fabs(value);

  // Enough for the largest number with the most decimals.
  std::array<char, 512> buffer;
  char* const begin = buffer.data();
  char* const end = begin + buffer.size();

  std::string_view digits;
  const auto until = [&](std::to_chars_result result)
  {
    ASSERT(result.ec == std::errc(), "The buffer is large enough.");
    digits = {begin, result.ptr};
  };

  if (!std::isfinite(value) || (type == 0 && precision == -1))
  {
    digits = numberText(size, buffer);
  }
  else if (isForIntegers())
  {
    const int base = type == 'b' ? 2 : type == 'o' ? 8 : 16;
    until(std::to_chars(begin, end, static_cast<uint64_t>(size), base));
    if (type == 'X')
    {
      for (char& c : buffer)
      {
        if (c >= 'a' && c <= 'f') c -= 'a' - 'A';
      }
    }
  }
  else
  {
    const auto how = type == 'e'   ? std::chars_format::scientific
                     : type == 'g' ? std::chars_format::general
                                   : std::chars_format::fixed;
    until(std::to_chars(begin, end, size, how, precision == -1 ? 6 : precision));
  }

  const int padding = width - static_cast<int>(sign.size() + digits.size());
  if (zeros && align == Align::None && std::isfinite(value) && padding > 0)
  {
    return std::string(sign) + std::string(padding, '0') + std::string(digits);
  }
  return pad(*this, Align::Right, sign, digits);
}

std::string Format::write(std::string_view text) const
{
  if (precision != -1)
  {
    // Up to where the character after the last one starts.
    int count = 0;
    for (size_t i = 0; i < text.size(); i++)
    {
      if (isContinuation(text[i]) || count++ < precision) continue;
      text = text.substr(0, i);
      break;
    }
  }
  return pad(*this, Align::Left, "", text);
}
