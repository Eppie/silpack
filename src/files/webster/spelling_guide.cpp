#include "files/webster/spelling_guide.h"

namespace silpack::webster {

void SpellingGuide::next(std::string_view model, std::uint8_t letter) {
  constexpr std::uint32_t kRecordLimit = 1 << 5;
  constexpr std::size_t kMaxSkipped = 3;
  bool isRight = letterAt(model, position_) == letter;
  if (isRight) {
    ++position_;
  } else {
    // Some letters of the model may be missing here. Otherwise, take this one as a substitute.
    std::size_t skipped = 1;
    while (skipped <= kMaxSkipped && letterAt(model, position_ + skipped) != letter) ++skipped;
    position_ += skipped <= kMaxSkipped ? skipped + 1 : 1;
  }
  record_ = record_ << 1 | isRight;
  if (record_ >= kRecordLimit * 2) record_ = (record_ & (kRecordLimit - 1)) | kRecordLimit;
}

}  // namespace silpack::webster
