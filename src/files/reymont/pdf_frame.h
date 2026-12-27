#pragma once

#include <cstddef>
#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <string_view>

namespace silpack::reymont {

// Replaces numbers in the lines of a PDF file by simpler ones, or restores them. The numbers of
// objects become relative to the last one, and a page number that is one higher than the last
// becomes an equals sign.
class NumberShortener {
 public:
  std::string shorten(std::string_view line) { return convert(line, false); }
  std::string restore(std::string_view line) { return convert(line, true); }

 private:
  std::string convert(std::string_view line, bool restores);
  std::string convertReferences(std::string_view line, bool restores);
  std::string convertPageNumber(std::string_view line, bool restores);

  std::int64_t lastObject_ = 0;
  std::int64_t lastParent_ = 0;
  std::int64_t lastPage_ = 0;
};

// Follows a PDF file line by line, and knows the positions that it contains.
class PositionFollower {
 public:
  /// Takes in the next line, which starts at `position` in the file.
  void next(std::string_view line, std::size_t position);
  /// What the next line should be, if it only consists of a position. Empty if not.
  std::string expected() const;

 private:
  std::map<std::int64_t, std::size_t> objects_;  // positions by number
  enum class Place { kElsewhere, kTableStart, kTable, kTableReference };
  Place place_ = Place::kElsewhere;
  std::int64_t entry_ = 0;  // the number of the next one in the table
  std::size_t tablePosition_ = 0;
};

/// The line that says how long a stream is.
std::string lengthLine(std::size_t length);
/// The size of the stream that starts after `head`, which is the rest of the stream's object from
/// the line with the length on. Nothing if this is something else.
std::optional<std::size_t> streamLength(std::string_view object);

}  // namespace silpack::reymont
