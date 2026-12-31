#include "core/model/match_model.h"

#include <algorithm>
#include <utility>

#include "core/model/stretch_squash.h"

namespace silpack {
namespace {

constexpr int kTableBits = 22;
constexpr std::size_t kLongestCompared = 400;
constexpr std::size_t kLongEnoughToForgive = 32;  // bytes right since the last wrong guess
constexpr int kMissLevels = 16;
constexpr float kMinProbability = 1e-5f;  // long matches are very reliable

}  // namespace

MatchModel::MatchModel(std::size_t minLength, int maxMisses)
    : minLength_(minLength),
      maxMisses_(maxMisses),
      lastSeen_(std::size_t{1} << kTableBits),
      reliability_(kLengthLevels * kMissLevels * 2) {}

void MatchModel::share(std::span<MatchModel*> models) {
  auto published = std::make_shared<Published>();
  published->streams.resize(models.size());
  published->latest.resize(std::size_t{1} << kTableBits);
  for (std::size_t i = 0; i < models.size(); ++i) {
    models[i]->published_ = published;
    models[i]->stream_ = static_cast<std::uint32_t>(i);
  }
}

void MatchModel::continueFrom(const MatchModel& other) {
  auto published = std::move(published_);
  const std::uint32_t stream = stream_;
  *this = other;
  published_ = std::move(published);
  stream_ = stream;
  if (situation_) situation_ = reliability_.data() + (other.situation_ - other.reliability_.data());
}

void MatchModel::publish() {
  if (!published_) return;
  auto& bytes = published_->streams[stream_];
  bytes.insert(bytes.end(), pending_.begin(), pending_.end());
  // A match needs a byte after it. Hold back the last hash until the next block.
  if (!keys_.empty()) {
    std::size_t position = bytes.size() - keys_.size() + 1;
    for (std::size_t i = 0; i + 1 < keys_.size(); ++i, ++position) {
      if (position >= minLength_)
        published_->latest[keys_[i]] = {stream_, static_cast<std::uint32_t>(position)};
    }
    keys_.front() = keys_.back();
    keys_.resize(1);
  }
  pending_.clear();
}

void MatchModel::next(const Bytes& history) {
  if (published_) pending_.push_back(history.back());
  if (position_ > 0) {
    if ((source_ ? *source_ : history)[position_] == history.back()) {
      ++length_;
    } else {
      length_ = 0;
      ++misses_;
    }
    ++position_;
    if (source_ && position_ == source_->size()) {
      length_ = 0;
      position_ = 0;
    }
    if (misses_ > maxMisses_ || position_ == 0) {
      position_ = 0;
      source_ = nullptr;
    }
  }
  if (history.size() >= minLength_) findMatch(history);
  if (length_ > kLongEnoughToForgive) misses_ = 0;

  expected_.reset();
  if (position_ > 0) expected_ = (source_ ? *source_ : history)[position_];
}

void MatchModel::findMatch(const Bytes& history) {
  const std::size_t size = history.size();
  std::uint64_t hash = 0;
  for (std::size_t i = 1; i <= minLength_; ++i) hash = (hash + history[size - i] + 1) * 0x2F0B4C47D1A9B6E5;
  const auto key = static_cast<std::uint32_t>(hash >> (64 - kTableBits));
  std::uint32_t& lastSeen = lastSeen_[key];
  if (published_) keys_.push_back(key);
  if (position_ == 0 || length_ < minLength_) {
    auto consider = [&](const Bytes& bytes, std::size_t after) {
      std::size_t length = 0;
      const std::size_t limit = std::min({kLongestCompared, after, size});
      while (length < limit && bytes[after - 1 - length] == history[size - 1 - length]) ++length;
      if (length >= minLength_ && length > length_) {
        position_ = after;
        source_ = &bytes == &history ? nullptr : &bytes;
        length_ = length;
        misses_ = 0;
      }
    };
    if (lastSeen > 0) consider(history, lastSeen);
    if (published_) {
      const auto other = published_->latest[key];
      if (other.position && other.stream != stream_)
        consider(published_->streams[other.stream], other.position);
    }
  }
  lastSeen = static_cast<std::uint32_t>(size);
}

std::optional<int> MatchModel::expectedBit(std::uint32_t partialByte) const {
  if (!expected_) return std::nullopt;
  std::uint32_t rest = *expected_ | 0x100u;
  int lastBit = 0;
  while (rest > partialByte) {
    lastBit = static_cast<int>(rest & 1);
    rest >>= 1;
  }
  if (rest != partialByte) return std::nullopt;
  return lastBit;
}

std::size_t MatchModel::lengthLevel() const {
  if (length_ < 16) return length_;
  if (length_ < 32) return 16 + (length_ - 16) / 4;
  if (length_ < 64) return 20 + (length_ - 32) / 8;
  if (length_ < 512) return 24 + (length_ - 64) / 64;
  return kLengthLevels - 1;
}

void MatchModel::predict(std::uint32_t partialByte, bool active, float* inputs) {
  situation_ = nullptr;
  inputs[0] = inputs[1] = 0.0f;
  const auto bit = expectedBit(partialByte);
  if (!active || !bit) return;

  const auto misses = static_cast<std::size_t>(std::min(misses_, kMissLevels - 1));
  situation_ = &reliability_[(lengthLevel() * kMissLevels + misses) * 2 + static_cast<std::size_t>(*bit)];
  inputs[0] = stretch(situation_->p1());
  inputs[1] = (situation_->p1() - 0.5f) * 2.0f;
}

void MatchModel::update(int bit) {
  if (situation_) situation_->update(bit, kMinProbability);
}

}  // namespace silpack
