#include "files/mozilla/ecoff_record_coder.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <optional>

#include "core/hash.h"

namespace silpack::mozilla {

EcoffRecordCoder::EcoffRecordCoder(SymbolCoder& coder)
    : coder_(coder),
      model_({.bits = 8, .contexts = 10, .hints = 2, .mixerContextSizes = {64, 256}, .tableBits = 16}) {}

void EcoffRecordCoder::code(std::span<std::uint8_t> bytes, std::uint64_t about) {
  const Bytes& before = previous_[about];
  std::unordered_map<std::uint64_t, std::size_t> lastSeen;  // positions behind the same 3 bytes
  std::size_t agreed = 0;  // for how long the table has been the same as the previous one
  for (std::size_t i = 0; i < bytes.size(); ++i) {
    const auto at = [&](std::size_t back) -> std::uint64_t { return i >= back ? bytes[i - back] : 0; };
    const auto old = [&](std::size_t place) -> std::uint64_t {
      return place < before.size() ? before[place] : 256;
    };
    const std::uint64_t column = hashOf({about, i % 8});
    const std::uint64_t last3 = hashOf({at(1), at(2), at(3)});
    const std::array<std::optional<std::uint64_t>, 10> contexts = {
        hashOf({about, std::min<std::size_t>(i, 2048)}),
        hashOf({column, old(i), old(i) == 256 ? 0 : old(i + 1)}),
        hashOf({column, at(1)}),
        hashOf({column, at(8), at(16)}),
        hashOf({at(1), at(2)}),
        last3,
        hashOf({last3, at(4), at(5)}),
        hashOf({column, at(16), at(1)}),
        hashOf({column, at(24), at(1)}),
        hashOf({about, i, at(1), at(2)})};
    std::array<Hint, 2> hints;
    if (i < before.size()) hints[0] = {before[i], std::min<std::size_t>(agreed, 63)};
    const auto seen = lastSeen.find(last3);
    if (seen != lastSeen.end()) hints[1] = {bytes[seen->second], i % 8};
    const std::array<std::size_t, 2> mixerContexts = {std::min<std::size_t>(agreed, 63),
                                                      hashOf({column}) >> 56};
    model_.begin(contexts, hints, mixerContexts);
    lastSeen[last3] = i;
    bytes[i] = static_cast<std::uint8_t>(coder_.codeWith(model_, bytes[i]));
    agreed = i < before.size() && before[i] == bytes[i] ? agreed + 1 : 0;
  }
  previous_[about].assign(bytes.begin(), bytes.end());
}

}  // namespace silpack::mozilla
