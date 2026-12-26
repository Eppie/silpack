#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <map>
#include <optional>
#include <string>

#include "core/input/tar.h"

namespace silpack {

// Follows the structure of a tar: headers, contents and padding.
class TarState {
 public:
  void next(std::uint8_t byte);

  bool insideHeader() const { return insideHeader_; }
  bool insideContent() const { return !insideHeader_ && contentLeft_ > 0; }
  /// Bytes of content still to come in this file.
  std::size_t contentLeft() const { return contentLeft_; }

  /// Position in the current header.
  std::size_t headerPosition() const { return position_; }
  /// The byte at this position in the header before this one.
  std::uint8_t previousHeaderByte() const { return previousHeader_[position_]; }
  /// Whether the byte just read matched the one in the header before this one.
  bool matchesPreviousHeader() const {
    return position_ > 0 && header_[position_ - 1] == previousHeader_[position_ - 1];
  }

  /// The next byte, where the tar format determines it: padding and checksums.
  std::optional<std::uint8_t> certainByte() const;

  /// A small number for the kind of file, at most kMaxKind. Files whose names differ only
  /// in digits, such as play1.xml and play2.xml, are of the same kind.
  int fileKind() const { return fileKind_; }
  static constexpr int kMaxKind = 31;

 private:
  void finishHeader();

  bool insideHeader_ = true;
  std::array<std::uint8_t, kTarBlock> header_{};
  std::array<std::uint8_t, kTarBlock> previousHeader_{};
  std::size_t position_ = 0;
  std::size_t contentLeft_ = 0;
  std::size_t blocksLeft_ = 0;  // bytes left including the padding
  std::map<std::string, int> kinds_;
  int fileKind_ = 0;
};

}  // namespace silpack
