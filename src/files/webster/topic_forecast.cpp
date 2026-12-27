#include "files/webster/topic_forecast.h"

#include <algorithm>
#include <bit>
#include <cmath>

#include "core/hash.h"

namespace silpack::webster {

void TopicForecast::next(std::uint8_t byte, const EntryState& state) {
  const auto c = static_cast<std::uint8_t>(byte | 32);
  if (c >= 'a' && c <= 'z') {
    readingHead_ = state.element() == Element::kHeadword;
    const auto i = current_.size();
    current_ += static_cast<char>(c);
    std::erase_if(active_, [&](const Candidate& candidate) {
      const auto& word = words_[candidate.id].spelling;
      return word.size() <= i || word[i] != static_cast<char>(c);
    });
  } else if (!current_.empty() || byte == openingTag(Element::kHeadword)) {
    addWord();
    current_.clear();
    if (byte == openingTag(Element::kHeadword)) {
      newEntry_ = true;
      head_ = 0;
      count_ = 0;
    }
    start();
  } else {
    return;
  }
  forecast();
}

void TopicForecast::addWord() {
  if (current_.size() < 3 || current_.size() > 32) return;
  if (collecting_) {
    additions_.push_back({current_, readingHead_, newEntry_});
    newEntry_ = false;
  }
  associate(current_, readingHead_);
}

void TopicForecast::import(const TopicForecast& other) {
  // Extend the graph using the other section's words without changing our current entry.
  const auto anchors = anchors_;
  const auto count = count_;
  const auto head = head_;
  for (const auto& word : other.additions_) {
    if (word.newEntry) {
      count_ = 0;
      head_ = 0;
    }
    associate(word.spelling, word.head);
  }
  anchors_ = anchors;
  count_ = count;
  head_ = head;
}

void TopicForecast::associate(const std::string& spelling, bool head) {
  const auto [where, isNew] = byHash_.try_emplace(hashText(spelling), static_cast<Id>(words_.size()));
  if (isNew) words_.push_back({spelling});
  const auto id = where->second;
  Word& word = words_[id];
  ++total_;
  if (++word.count > 16 + total_ / 900) return;  // ignore common function words
  if (head) head_ = id + 1;

  const auto connect = [&](Id other) {
    if (other == id) return;
    words_[other].link(id);
    word.link(other);
  };
  if (head_) connect(head_ - 1);
  for (std::size_t i = 0; i < count_; ++i) {
    if (anchors_[i] + 1 != head_) connect(anchors_[i]);
  }
  if (count_ < kAnchors) ++count_;
  std::move_backward(anchors_.begin(), anchors_.begin() + static_cast<std::ptrdiff_t>(count_) - 1,
                     anchors_.begin() + static_cast<std::ptrdiff_t>(count_));
  anchors_[0] = id;
}

void TopicForecast::start() {
  active_.clear();
  const auto related = [&](Id id, float scale) {
    const auto& word = words_[id];
    const auto n = std::min<std::size_t>(word.added, kNearby);
    scale /= static_cast<float>(n + 12);
    for (std::size_t i = 0; i < n; ++i) {
      const auto other = word.nearby[i];
      const float weight = scale / std::sqrt(1.0f + static_cast<float>(words_[other].count));
      active_.push_back({other, weight});
    }
  };
  if (head_) related(head_ - 1, 1.5f);
  for (std::size_t i = 0; i < count_; ++i) {
    related(anchors_[i], 1.0f / (1.0f + static_cast<float>(i)));
    active_.push_back({anchors_[i], 0.03f / (1.0f + static_cast<float>(i))});
  }
}

void TopicForecast::forecast() {
  chances_.fill(0.0f);
  float sum = 0.0f;
  const std::size_t at = current_.size();
  for (const auto& candidate : active_) {
    const auto& word = words_[candidate.id].spelling;
    if (at == word.size()) {
      chances_[' '] += 0.7f * candidate.weight;
      chances_[','] += 0.15f * candidate.weight;
      chances_['.'] += 0.15f * candidate.weight;
    } else {
      const auto letter = static_cast<std::uint8_t>(word[at]);
      const float cap = at == 0 ? candidate.weight * 0.1f : 0;
      chances_[letter] += candidate.weight - cap;
      chances_[letter - 32u] += cap;
    }
    sum += candidate.weight;
  }
  support_ = std::min<std::size_t>(7, static_cast<std::size_t>(std::bit_width(active_.size())));
  if (sum > 0) {
    for (auto& p : chances_) p = p * (0.99f / sum) + 0.01f / 256;
  } else {
    chances_.fill(1.0f / 256);
  }
  favorite_ = static_cast<std::size_t>(std::max_element(chances_.begin(), chances_.end()) - chances_.begin());
}

}  // namespace silpack::webster
