#include "files/samba/code_page.h"

#include <algorithm>
#include <array>
#include <charconv>
#include <cstddef>
#include <optional>
#include <string>
#include <utility>

namespace silpack::samba {
namespace {

constexpr std::string_view kRunLine = "\x01\n";

std::string_view asText(ByteView bytes) { return {reinterpret_cast<const char*>(bytes.data()), bytes.size()}; }
void append(Bytes& bytes, std::string_view more) { bytes.insert(bytes.end(), more.begin(), more.end()); }

/// Cuts off the first line, with the line feed that ends it.
std::string_view takeLine(std::string_view& text) {
  const std::size_t length = std::min(text.find('\n'), text.size() - 1) + 1;
  const std::string_view line = text.substr(0, length);
  text.remove_prefix(length);
  return line;
}

// How the lines of a file are written.
class Style {
 public:
  /// If the line is an entry, copies its style.
  std::optional<CodePage::Entry> learn(std::string_view line) {
    std::string_view rest = line;
    const auto code = takeNumber(rest);
    const std::size_t space = rest.find("0x");
    if (!code || space == std::string_view::npos) return std::nullopt;
    const std::string_view between = std::exchange(rest, rest.substr(space)).substr(0, space);
    const auto character = takeNumber(rest);
    const std::size_t nameStart = rest.find_first_of("ABCDEFGHIJKLMNOPQRSTUVWXYZ");
    if (!character || nameStart == std::string_view::npos) return std::nullopt;
    between_ = between;
    beforeName_ = rest.substr(0, nameStart);
    end_ = line.ends_with("\r\n") ? "\r\n" : "\n";
    return CodePage::Entry{*code, *character};
  }

  std::string write(CodePage::Entry entry, const CharacterNames& names) const {
    std::string line = "0x";
    appendHex(line, entry.code, entry.code > 0xFF ? 4 : 2);
    line.append(between_).append("0x");
    appendHex(line, entry.character, 4);
    return line.append(beforeName_).append(names.nameOf(entry.character)).append(end_);
  }

  /// Reads the numbers of a line. The rest may be different from how we would write it.
  static std::optional<CodePage::Entry> read(std::string_view line) { return Style().learn(line); }

 private:
  std::optional<std::uint16_t> takeNumber(std::string_view& text) {
    if (!text.starts_with("0x")) return std::nullopt;
    std::uint16_t number = 0;
    const auto [end, error] = std::from_chars(text.data() + 2, text.data() + text.size(), number, 16);
    if (error != std::errc{}) return std::nullopt;
    const auto length = static_cast<std::size_t>(end - text.data());
    for (const char c : text.substr(2, length - 2)) {
      if (c >= 'a') isSmall_ = true;
      if (c >= 'A' && c <= 'F') isSmall_ = false;
    }
    text.remove_prefix(length);
    return number;
  }

  void appendHex(std::string& text, unsigned number, int digits) const {
    for (int shift = 4 * (digits - 1); shift >= 0; shift -= 4) {
      text += (isSmall_ ? "0123456789abcdef" : "0123456789ABCDEF")[number >> shift & 15];
    }
  }

  std::string between_;
  std::string beforeName_;
  std::string end_;
  bool isSmall_ = false;
};

}  // namespace

CodePage takeApart(ByteView file, const CharacterNames& names) {
  CodePage page;
  std::optional<Style> style;
  CodePage::Entry before;
  bool insideRun = false;
  for (std::string_view left = asText(file); !left.empty();) {
    const std::string_view line = takeLine(left);
    const auto entry = Style::read(line);
    if (entry && style && style->write(*entry, names) == line) {
      if (!insideRun) {
        append(page.text, kRunLine);
        page.runs.push_back({before, {}});
      }
      insideRun = true;
      page.runs.back().entries.push_back(*entry);
      continue;
    }
    insideRun = false;
    // A literal marker takes a run of its own. Extracted runs are never empty.
    if (line == kRunLine) page.runs.push_back({before, {}});
    append(page.text, line);
    if (!entry) continue;
    if (!style) style.emplace();
    before = style->learn(line).value();
  }
  return page;
}

Bytes putTogether(const CodePage& page, const CharacterNames& names) {
  Bytes file;
  Style style;
  auto run = page.runs.begin();
  for (std::string_view left = asText(page.text); !left.empty();) {
    const std::string_view line = takeLine(left);
    if (line != kRunLine || run == page.runs.end()) {
      append(file, line);
      style.learn(line);
      continue;
    }
    if (run->entries.empty()) append(file, line);
    for (const CodePage::Entry& entry : run->entries) append(file, style.write(entry, names));
    ++run;
  }
  return file;
}

void findRuns(CodePage& page) {
  CodePage::Entry before;
  for (std::string_view left = asText(page.text); !left.empty();) {
    const std::string_view line = takeLine(left);
    if (const auto entry = Style::read(line)) before = *entry;
    if (line == kRunLine) page.runs.push_back({before, {}});
  }
}

}  // namespace silpack::samba
