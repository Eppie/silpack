#include "core/input/tar_state.h"

#include <algorithm>
#include <cctype>

namespace silpack {
namespace {

constexpr std::size_t kNameLength = 100;
constexpr std::size_t kChecksumOffset = 148;
constexpr std::size_t kChecksumDigits = 6;
constexpr std::size_t kChecksumLength = 8;

/// "xml/play12.xml" becomes "play".
std::string kindName(const std::array<std::uint8_t, kTarBlock>& header) {
  std::string name(header.begin(), std::find(header.begin(), header.begin() + kNameLength, 0));
  name = name.substr(name.rfind('/') + 1);
  name = name.substr(0, name.find('.'));
  while (!name.empty() && std::isdigit(static_cast<unsigned char>(name.back()))) name.pop_back();
  return name;
}

}  // namespace

void TarState::next(std::uint8_t byte) {
  if (insideHeader_) {
    header_[position_++] = byte;
    if (position_ == kTarBlock) finishHeader();
    return;
  }
  if (contentLeft_ > 0) --contentLeft_;
  if (--blocksLeft_ == 0) insideHeader_ = true;
}

void TarState::finishHeader() {
  position_ = 0;
  if (header_[0] == 0) return;  // the end-of-archive area is all zeros

  contentLeft_ = tarContentSize(header_);
  blocksLeft_ = (contentLeft_ + kTarBlock - 1) / kTarBlock * kTarBlock;
  insideHeader_ = blocksLeft_ == 0;
  previousHeader_ = header_;
  fileKind_ =
      kinds_.try_emplace(kindName(header_), 1 + static_cast<int>(kinds_.size()) % kMaxKind).first->second;
}

std::optional<std::uint8_t> TarState::certainByte() const {
  if (!insideHeader_) {
    if (contentLeft_ > 0) return std::nullopt;
    return std::uint8_t{0};
  }
  if (position_ < kChecksumOffset || position_ >= kChecksumOffset + kChecksumDigits || header_[0] == 0) {
    return std::nullopt;
  }
  // The sum of all bytes of the header, counting the checksum itself as spaces. What
  // follows the checksum is assumed to be the same as in the header before this one.
  unsigned sum = kChecksumLength * ' ';
  for (std::size_t i = 0; i < kChecksumOffset; ++i) sum += header_[i];
  for (std::size_t i = kChecksumOffset + kChecksumLength; i < kTarBlock; ++i) sum += previousHeader_[i];
  const auto digit = kChecksumOffset + kChecksumDigits - 1 - position_;
  return static_cast<std::uint8_t>('0' + ((sum >> (3 * digit)) & 7));
}

}  // namespace silpack
