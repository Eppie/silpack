#pragma once

#include <cstdint>

#include "core/coding/bit_predictor.h"
#include "core/text/sparse_bit_correction.h"
#include "files/webster/markup_codes.h"

namespace silpack::webster {

// Learn small remaining biases in the bit forecast by position inside
// an entry. Near the first words of a field, the spelling of the heading
// can reveal a likely construction even across unrelated entries.
class StructureCorrection {
 public:
  // New workers inherit the prefix's statistics. The most recent bytes
  // and tag of the prefix do not describe the start of another section.
  void continueFrom(const StructureCorrection& other) { correction_.copyWeightsFrom(other.correction_); }

  BitProbability32 predict(BitProbability32 base) {
    if (!correction_.begin(base)) return base;
    const float sign = correction_.sign();
    const unsigned confidence = correction_.confidence();
    const auto add = [&](unsigned key, float scale) {
      correction_.add((key * 2654435769u) >> (32 - kBits), scale);
    };
    // Measure both a preference for either branch of this partial byte,
    // and how much to trust the favorite at this confidence.
    unsigned index = 0;
    const auto context = [&](unsigned a, unsigned b = 0) {
      const unsigned key = ((a * 131071 + b) * 4093 + index++) * 4093;
      add(key + partial_, 1);
      add(key + 256 + confidence, sign);
    };
    const unsigned last = recent_ & 255;
    const unsigned distance = since_ < 4 ? since_ : since_ < 12 ? 4 : since_ < 24 ? 5 : 6;
    context(tag_);
    context(tag_, last);
    context(tag_, distance);
    context(last, distance);
    context(tag_ * 8 + distance, last);
    context(tag_, recent_ & 65535);
    if (since_ < 32 &&
        (tag_ == closingTag(Element::kHeadword) || tag_ == openingTag(Element::kDefinition) ||
         tag_ == openingTag(Element::kPartOfSpeech) || tag_ == closingTag(Element::kPartOfSpeech))) {
      context(length_ < 6 ? 2 : length_ > 9 ? 4 : 0, tag_);
      context(ending_ & 65535, tag_);
      context(ending_ & 0xffffff, tag_);
      context(ending_ & 0xffffff, last);
      context(start_, tag_);
      context(start_, last);
    }
    return correction_.predict();
  }

  void learn(int bit) {
    partial_ = partial_ * 2 + static_cast<unsigned>(bit);
    correction_.learn(bit, .012f);
  }

  // Observe every byte, including the separately supplied spellings.
  void endByte(std::uint8_t byte) {
    if (byte == openingTag(Element::kHeadword)) {
      inside_ = true;
      start_ = ending_ = length_ = 0;
    } else if (byte == closingTag(Element::kHeadword)) {
      inside_ = false;
    } else if (inside_) {
      const unsigned c = byte | 32u;
      if (c >= 'a' && c <= 'z') {
        if (length_ < 2) start_ = start_ * 256 + c;
        ending_ = ending_ * 256 + c;
        ++length_;
      }
    }
    if (isTag(byte) || byte == kNewParagraph || byte == kLineBreak) {
      tag_ = byte;
      since_ = 0;
    } else {
      ++since_;
    }
    recent_ = recent_ * 256 + byte;
    partial_ = 1;
  }

 private:
  static constexpr unsigned kBits = 21;
  text::SparseBitCorrection<2 * 12> correction_{1u << kBits};
  unsigned partial_ = 1;
  unsigned start_ = 0, ending_ = 0, length_ = 0;
  unsigned recent_ = 0, tag_ = 0, since_ = 0;
  bool inside_ = false;
};

}  // namespace silpack::webster
