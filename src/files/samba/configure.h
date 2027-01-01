#pragma once

#include <algorithm>
#include <charconv>
#include <cstddef>
#include <string>
#include <string_view>
#include <utility>

#include "core/array.h"
#include "core/bytes.h"

namespace silpack::samba {

// Autoconf puts line numbers in diagnostics and #line directives. Inserting
// lines in the script changes all the numbers below. Whole sections of a
// unified diff can follow from just the two starting line numbers.
class Configure {
 public:
  Bytes script(std::string_view text, bool restore) {
    lines_.clear();
    hunks_.clear();
    std::string result;
    while (!text.empty()) {
      std::string line(takeLine(text));
      const std::string number = std::to_string(lines_.size() + 2);
      const std::size_t start = numberStart(line);
      bool generated = false;
      if (start != std::string::npos) {
        const auto suffix = std::string_view(line).substr(start);
        if (restore && suffix.starts_with(kMarker)) {
          if (suffix.size() >= 2 && suffix[1] == kMarker)
            line.erase(start, 1);
          else
            line.replace(start, 1, number);
        }
        const auto tail = std::string_view(line).substr(start);
        generated = tail.starts_with(number) && tail.size() > number.size() &&
                    (tail[number.size()] == ':' || tail[number.size()] == ' ');
        if (!restore && tail.starts_with(kMarker)) {
          result.append(line, 0, start).push_back(kMarker);
          result.append(tail);
        } else if (!restore && generated) {
          result.append(line, 0, start).push_back(kMarker);
          result.append(tail.substr(number.size()));
        } else {
          result += line;
        }
      } else {
        result += line;
      }
      lines_.push_back({std::move(line), generated ? start : std::string::npos, number.size()});
    }
    // Unified diffs normally include three lines on each side of a change
    // and merge the groups if those margins would touch.
    constexpr std::size_t kContext = 3;
    for (std::size_t i = 0; i < lines_.size(); ++i) {
      if (lines_[i].start == std::string::npos) continue;
      const auto begin = i - std::min(i, kContext);
      const auto end = std::min(lines_.size(), i + kContext + 1);
      if (!hunks_.empty() && begin <= hunks_.back().end)
        hunks_.back().end = end;
      else
        hunks_.push_back({begin, end});
    }
    return {result.begin(), result.end()};
  }

  Bytes patch(std::string_view text, bool restore) const {
    std::string result;
    while (!text.empty()) {
      const auto rest = text;
      const auto line = takeLine(text);
      if (line.starts_with(kMarker)) {
        if (!restore) {
          result.push_back(kMarker);
        } else if (line.size() >= 2 && line[1] == kMarker) {
          result.append(line.substr(1));
          continue;
        } else {
          auto numbers = line.substr(1);
          std::size_t first, count, oldStart, newStart;
          if (read(numbers, first, ' ') && read(numbers, count, ' ') && read(numbers, oldStart, ' ') &&
              read(numbers, newStart, '\n') && first < hunks_.size() && count <= hunks_.size() - first) {
            for (std::size_t i = first; i < first + count; ++i) {
              const std::size_t offset = hunks_[i].begin - hunks_[first].begin;
              result += generate(hunks_[i], oldStart + offset, newStart + offset);
            }
            continue;
          }
        }
      } else if (!restore && line.starts_with("@@ -")) {
        if (const auto length = match(rest, result)) {
          text = rest.substr(length);
          continue;
        }
      }
      result.append(line);
    }
    return {result.begin(), result.end()};
  }

 private:
  static constexpr char kMarker = 1;

  struct Line {
    std::string text;
    std::size_t start;
    std::size_t digits;
    void appendTo(std::string& out, std::size_t number) const {
      out.append(text, 0, start).append(std::to_string(number)).append(text, start + digits);
    }
  };
  struct Hunk {
    std::size_t begin;
    std::size_t end;
  };

  static std::string_view takeLine(std::string_view& text) {
    const auto end = text.find('\n');
    const auto size = end == std::string_view::npos ? text.size() : end + 1;
    return std::exchange(text, text.substr(size)).substr(0, size);
  }

  static std::size_t numberStart(std::string_view line) {
    constexpr std::string_view directive = "#line ";
    constexpr std::string_view diagnostic = "configure:";
    if (line.starts_with(directive)) return directive.size();
    const auto at = line.find(diagnostic);
    return at == std::string_view::npos ? at : at + diagnostic.size();
  }

  static bool read(std::string_view& text, std::size_t& value, char separator) {
    const auto end = text.data() + text.size();
    const auto [next, error] = std::from_chars(text.data(), end, value);
    if (error != std::errc{} || next == end || *next != separator) return false;
    text.remove_prefix(static_cast<std::size_t>(next - text.data()) + 1);
    return true;
  }

  std::string generate(Hunk hunk, std::size_t oldStart, std::size_t newStart) const {
    const auto count = std::to_string(hunk.end - hunk.begin);
    std::string result = "@@ -";
    result.append(std::to_string(oldStart)).append(",").append(count).append(" +");
    result.append(std::to_string(newStart)).append(",").append(count).append(" @@\n");
    for (std::size_t i = hunk.begin; i < hunk.end; ++i) {
      const auto& line = lines_[i];
      if (line.start == std::string::npos) {
        result += ' ';
        result += line.text;
      } else {
        const std::size_t offset = i - hunk.begin + 1;
        result += '-';
        line.appendTo(result, oldStart + offset);
        result += '+';
        line.appendTo(result, newStart + offset);
      }
    }
    return result;
  }

  // The patch might be for an earlier version of the script. Its line
  // numbers may have shifted, so try groups with the same line count and
  // require an exact match of all lines, including the unchanged context.
  std::size_t match(std::string_view text, std::string& result) const {
    auto header = text.substr(4);
    std::size_t oldStart, newStart, count;
    if (!read(header, oldStart, ',') || !read(header, count, ' ') || !header.starts_with('+')) return 0;
    header.remove_prefix(1);
    if (!read(header, newStart, ',')) return 0;
    for (std::size_t first = 0; first < hunks_.size(); ++first) {
      if (hunks_[first].end - hunks_[first].begin != count) continue;
      std::size_t length = 0;
      std::size_t i = first;
      for (; i < hunks_.size(); ++i) {
        const auto offset = hunks_[i].begin - hunks_[first].begin;
        const auto group = generate(hunks_[i], oldStart + offset, newStart + offset);
        if (!text.substr(length).starts_with(group)) break;
        length += group.size();
      }
      if (length == 0) continue;
      result.push_back(kMarker);
      result.append(std::to_string(first)).append(" ").append(std::to_string(i - first)).append(" ");
      result.append(std::to_string(oldStart)).append(" ").append(std::to_string(newStart)).append("\n");
      return length;
    }
    return 0;
  }

  Array<Line> lines_;
  Array<Hunk> hunks_;
};

}  // namespace silpack::samba
