#include "files/reymont/text_line.h"

#include <charconv>
#include <cstdint>

namespace silpack::reymont {
namespace {

constexpr std::string_view kStart = "[(";
constexpr std::string_view kEnd = ")]TJ";
constexpr int kWidestSkip = 1'000'000;

bool needsEscape(char c) {
  const auto byte = static_cast<std::uint8_t>(c);
  return byte <= ' ' || byte > '~' || c == '(' || c == ')' || c == '\\';
}

void writeLetter(char c, std::string& code) {
  if (!needsEscape(c)) {
    code += c;
    return;
  }
  const auto byte = static_cast<std::uint8_t>(c);
  code += '\\';
  for (const int shift : {6, 3, 0}) code += static_cast<char>('0' + (byte >> shift & 7));
}

/// Removes a letter from the start of `code`.
std::optional<char> readLetter(std::string_view& code) {
  constexpr std::size_t kEscapeLength = 4;
  const bool isEscaped = code.starts_with('\\');
  if (code.size() < (isEscaped ? kEscapeLength : 1)) return std::nullopt;
  if (!isEscaped) {
    const char c = code[0];
    code.remove_prefix(1);
    return c;
  }
  unsigned value = 0;
  const auto [end, error] = std::from_chars(code.data() + 1, code.data() + kEscapeLength, value, 8);
  if (error != std::errc() || end != code.data() + kEscapeLength || value > 255) return std::nullopt;
  code.remove_prefix(kEscapeLength);
  return static_cast<char>(value);
}

}  // namespace

std::optional<TextLine> readLine(std::string_view code, std::size_t& length) {
  if (!code.starts_with(kStart)) return std::nullopt;
  TextLine line;
  std::string_view rest = code.substr(kStart.size());
  int skip = 0;
  while (!rest.starts_with(kEnd)) {
    if (rest.starts_with(')')) {
      const auto [end, error] = std::from_chars(rest.data() + 1, rest.data() + rest.size(), skip);
      if (error != std::errc() || end == rest.data() + rest.size() || *end != '(') return std::nullopt;
      if (skip < -kWidestSkip || skip > kWidestSkip) return std::nullopt;
      rest.remove_prefix(static_cast<std::size_t>(end + 1 - rest.data()));
    }
    const auto letter = readLetter(rest);
    if (!letter) return std::nullopt;
    line.letters += *letter;
    line.skips.push_back(-skip);
    skip = 0;
  }
  length = code.size() - rest.size() + kEnd.size();
  if (line.letters.empty() || writeLine(line) != code.substr(0, length)) return std::nullopt;
  return line;
}

std::string writeLine(const TextLine& line) {
  std::string code(kStart);
  for (std::size_t i = 0; i < line.letters.size(); ++i) {
    if (line.skips[i] != 0) code += ')' + std::to_string(-line.skips[i]) + '(';
    writeLetter(line.letters[i], code);
  }
  code += kEnd;
  return code;
}

}  // namespace silpack::reymont
