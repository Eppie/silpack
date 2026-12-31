#include "files/ooffice/data_coder.h"

#include <algorithm>
#include <stdexcept>

#include "core/hash.h"
#include "files/ooffice/x86_instruction_state.h"
#include "files/ooffice/import_ordinals.h"

namespace silpack::ooffice {
namespace {

using std::uint64_t;
using Guess = FieldModel::Guess;

constexpr std::size_t kFunctionFeatures = 10;
constexpr std::size_t kAddressFeatures = 7;

std::uint32_t signedDistance(std::int64_t distance, std::int64_t limit) {
  return static_cast<std::uint32_t>(std::clamp(distance, -limit, limit) + limit);
}

}  // namespace

DataCoder::DataCoder(FieldCoder& coder, std::span<std::uint8_t> image)
    : coder_(coder),
      image_(image),
      outline_(image.size()),
      functionCandidates_({.features = kFunctionFeatures, .situations = 32, .tableBits = 16}),
      addressCandidates_({.features = kAddressFeatures, .situations = 32, .tableBits = 16}),
      isPointer_({.name = "is pointer", .bits = 1, .sets = {256}, .tableBits = 16}),
      isFunction_({.name = "points to function", .bits = 1, .sets = {64}, .tableBits = 16}),
      function_(
          {.name = "function pointer", .sets = {2, 256}, .tableBits = 16, .scorer = &functionCandidates_}),
      address_({.name = "data pointer", .sets = {4, 256}, .tableBits = 16, .scorer = &addressCandidates_}) {}

const PeImage& DataCoder::codeHeader(const PeImage* parsed) {
  codeBytes(0, PeImage::kHeaderSize);
  if (parsed) return layout_ = *parsed;
  const auto decoded = PeImage::parse(outline_, outline_.size());
  if (!decoded) throw std::runtime_error("invalid PE header");
  return layout_ = *decoded;
}

void DataCoder::ByteModel::skip(std::uint8_t byte) {
  for (int shift = 7; shift >= 0; --shift) predictor_.update(byte >> shift & 1);
}

void DataCoder::codeByte(std::uint32_t position) {
  image_[position] = outline_[position] =
      static_cast<std::uint8_t>(coder_.codeWith(bytes_, image_[position]));
}

void DataCoder::codeBytes(std::uint32_t start, std::uint32_t end) {
  for (std::uint32_t i = start; i < end; ++i) codeByte(i);
}

std::uint32_t DataCoder::wordBefore(std::uint32_t position, std::uint32_t age) const {
  return position >= 4 * age ? readLe32(outline_, position - 4 * age) : 0;
}

void DataCoder::codeAllButPointers(std::uint32_t start, std::uint32_t end, SymbolCoder& symbols,
                                   progress::Stream& progress) {
  ImportOrdinals imports;
  const std::uint32_t placeholder = layout_.imageBase + PeImage::kHeaderSize;
  std::uint32_t position = start;
  for (; end - position >= 4; position += 4, progress.advance(4)) {
    if (codeIsPointer(position)) {
      pointers_.push_back(position);
      writeLe32(outline_, position, placeholder);
      for (std::uint32_t i = 0; i < 4; ++i) bytes_.skip(outline_[position + i]);
    } else {
      if (position >= layout_.iatRva && position < layout_.iatEndRva) {
        if (const auto entry = imports.code(symbols, readLe32(image_, position))) {
          // Keep the ordinary byte model in sync. The same entries often
          // appear again later, in the import lookup table.
          writeLe32(image_, position, *entry);
          writeLe32(outline_, position, *entry);
          for (std::uint32_t i = 0; i < 4; ++i) bytes_.skip(outline_[position + i]);
          continue;
        }
      }
      codeBytes(position, position + 4);
    }
  }
  codeBytes(position, end);
}

bool DataCoder::codeIsPointer(std::uint32_t position) {
  const auto word = [&](std::uint32_t age) -> uint64_t { return wordBefore(position, age); };
  const bool isPointer = coder_.code(
      isPointer_, layout_.isAddress(readLe32(image_, position)),
      {.contexts = {kinds_ & 0xFF, kinds_ & 0xFFFF, kinds_ & 0xFFFFFFFF, hashOf({word(1), kinds_ & 0xF}),
                    hashOf({word(1), word(2)}), hashOf({word(1), word(2), word(3), word(4)}),
                    hashOf({word(2), kinds_ & 0xFF}), hashOf({word(1) >> 24, kinds_ & 0xFFF}),
                    hashOf({word(1) >> 24, word(2) >> 24, word(3) >> 24, kinds_ & 7})},
       .guesses = {},
       .sets = {kinds_ & 0xFF}});
  kinds_ = kinds_ << 1 | isPointer;
  return isPointer;
}

void DataCoder::codePointers(const FunctionTable& functions,
                             const std::unordered_set<std::uint32_t>& mentioned) {
  tables_ = mentioned;
  constexpr std::size_t kMostPlaces = 0xFFFF;
  for (std::size_t i = 0; i < functions.size() && i < kMostPlaces; ++i) {
    const FunctionTable::Function& function = functions[static_cast<FunctionTable::Id>(i)];
    if (function.isPlaced) places_.push_back({function.address, function.isReferenced});
  }
  std::sort(places_.begin(), places_.end(),
            [](const Place& a, const Place& b) { return a.address < b.address; });

  for (const std::uint32_t address : mentioned) things_.push_back(address - layout_.imageBase);
  for (const PeImage::Section& section : layout_.sections) {
    if (section.isExecutable || section.rva != section.rawDataOffset) continue;
    const std::uint32_t end = section.rawDataOffset <= layout_.baseRelocFileOffset
                                  ? std::min(section.rawDataEnd, layout_.baseRelocFileOffset)
                                  : section.rawDataEnd;
    for (std::size_t at = std::size_t{section.rawDataOffset} + 4; at + 4 <= end; at += 4) {
      if (outline_[at - 1] == 0 && readLe32(outline_, at) != 0)
        things_.push_back(static_cast<std::uint32_t>(at));
    }
  }
  std::sort(things_.begin(), things_.end());
  things_.erase(std::unique(things_.begin(), things_.end()), things_.end());

  std::uint32_t last = 0;
  for (const std::uint32_t position : pointers_) {
    gap_ = static_cast<std::uint32_t>(atMost((position - last) / 4, 15));
    codePointer(position);
    last = position;
  }
}

void DataCoder::codePointer(std::uint32_t position) {
  if (gap_ > 1 || tables_.contains(position + layout_.imageBase)) slot_ = 0;
  const std::uint32_t old = readLe32(image_, position) - layout_.imageBase;
  const auto found = std::lower_bound(places_.begin(), places_.end(), old,
                                      [](const Place& p, std::uint32_t a) { return p.address < a; });
  const bool isPlace = found != places_.end() && found->address == old;
  const uint64_t word = wordBefore(position, 1),
                 next = outline_.size() - position >= 8 ? readLe32(outline_, position + 4) : 0;
  const bool isFunction =
      coder_.code(isFunction_, isPlace,
                  {.contexts = {hashOf({functionHistory_ & 0xFF, gap_}),
                                hashOf({functionHistory_ & 0xFFFF, gap_}), hashOf({word, gap_}),
                                hashOf({word, next, gap_}), hashOf({position >> 12, functionHistory_ & 1}),
                                hashOf({slot_, gap_, functionHistory_ & 1}),
                                hashOf({word, wordBefore(position, 2), next}),
                                hashOf({lastFunctions_ & 0xFFFF, gap_, functionHistory_ & 1})},
                   .guesses = {},
                   .sets = {(functionHistory_ & 3) * 16 + gap_}});
  std::uint32_t address = 0;
  if (isFunction) {
    const std::uint32_t number = codeFunction(position, static_cast<std::uint32_t>(found - places_.begin()));
    if (number >= places_.size()) throw std::runtime_error("invalid PE function pointer");
    address = places_[number].address;
  } else {
    address = codeAddress(position, old);
  }
  functionHistory_ = functionHistory_ << 1 | isFunction;
  writeLe32(image_, position, address + layout_.imageBase);
  ++slot_;
}

void DataCoder::describeFunctions(std::uint32_t position) {
  candidates_.clear();
  features_.clear();
  const auto last = static_cast<std::int64_t>(lastFunctions_ & 0xFFFF);
  const auto byGap = lastByGap_.find(gap_);
  const std::int64_t similar = byGap == lastByGap_.end() ? last : static_cast<std::int64_t>(byGap->second);
  const auto short_ = followers_.find(hashOf({1, lastFunctions_ & 0xFFFF})),
             long_ = followers_.find(hashOf({2, lastFunctions_ & 0xFFFFFFFF}));
  const std::int64_t follower1 = short_ == followers_.end() ? -1 : static_cast<std::int64_t>(short_->second);
  const std::int64_t follower2 = long_ == followers_.end() ? -1 : static_cast<std::int64_t>(long_->second);
  const uint64_t word = wordBefore(position, 1);

  const auto add = [&](std::int64_t number, std::int64_t order) {
    if (number < 0 || number >= static_cast<std::int64_t>(places_.size())) return;
    if (std::find(candidates_.begin(), candidates_.end(), static_cast<std::uint32_t>(number)) !=
        candidates_.end())
      return;
    const Place& place = places_[static_cast<std::size_t>(number)];
    const uint64_t isUsed = place.isReferenced, isAligned = place.address % 16 == 0;
    const uint64_t step = signedDistance(number - last, 6), similarStep = signedDistance(number - similar, 6);
    const uint64_t follows = (number == follower1) + 2u * (number == follower2), isFirst = slot_ == 0;
    const uint64_t rank = signedDistance(order, 6);
    candidates_.push_back(static_cast<std::uint32_t>(number));
    features_.insert(features_.end(),
                     {
                         hashOf({gap_, step, isUsed}),
                         hashOf({gap_, similarStep, isUsed}),
                         hashOf({gap_, rank, isUsed, isAligned}),
                         hashOf({gap_, follows, isUsed, isFirst}),
                         hashOf({gap_, follows, step, isUsed, rank}),
                         hashOf({gap_, similarStep, word}),
                         hashOf({functionHistory_ & 0xF, gap_, similarStep, isUsed, isAligned}),
                         hashOf({isFirst, rank, follows, isUsed}),
                         hashOf({gap_, slot_, rank, isUsed, follows}),
                         hashOf({gap_, step, rank, follows, isAligned, isUsed}),
                     });
  };
  constexpr std::int64_t kNear = 4;
  add(follower2, 0);
  add(follower1, 0);
  for (const std::int64_t center : {similar, last}) {
    for (std::int64_t i = -kNear; i <= kNear; ++i) add(center + i, 0);
  }
  // The next ones that nothing has referred to yet.
  std::int64_t order = 0;
  for (std::int64_t i = last + 1;
       i < static_cast<std::int64_t>(places_.size()) && order < 6 && i - last < 200; ++i) {
    if (!places_[static_cast<std::size_t>(i)].isReferenced) add(i, ++order);
  }
  order = 0;
  for (std::int64_t i = last - 1; i >= 0 && order > -3 && last - i < 200; --i) {
    if (!places_[static_cast<std::size_t>(i)].isReferenced) add(i, --order);
  }
  functionCandidates_.describe(candidates_, features_, 16, gap_ * 2 + (slot_ == 0));
  functionCandidates_.begin();
}

std::uint32_t DataCoder::codeFunction(std::uint32_t position, std::uint32_t number) {
  describeFunctions(position);
  const uint64_t last = lastFunctions_ & 0xFFFF, lastTwo = lastFunctions_ & 0xFFFFFFFF;
  const uint64_t word = wordBefore(position, 1);
  std::uint32_t result = 0;
  for (int i = 1; i >= 0; --i) {
    const uint64_t s = hashOf({result, static_cast<uint64_t>(i)});
    result = result << 8 |
             coder_.code(function_, number >> (8 * i) & 0xFF,
                         {.contexts = {hashOf({s, last}), hashOf({s, lastTwo}),
                                       hashOf({s, lastFunctions_ & 0xFFFFFFFFFFFF}), hashOf({s, gap_}),
                                       hashOf({s, slot_}), hashOf({s, slot_, last}), hashOf({s, word, gap_}),
                                       hashOf({s, last >> 6}), hashOf({s, lastFunctions_ >> 16 & 0xFFFF})},
                          .guesses = {},
                          .sets = {static_cast<std::size_t>(i), gap_ * 16 + atMost(slot_, 15)}});
  }
  followers_[hashOf({1, last})] = followers_[hashOf({2, lastTwo})] = result;
  lastByGap_[gap_] = result;
  lastFunctions_ = lastFunctions_ << 16 | result;
  if (result < places_.size()) places_[result].isReferenced = true;
  return result;
}

void DataCoder::describeAddresses(std::uint32_t position) {
  candidates_.clear();
  features_.clear();
  const auto byGap = lastByGap_.find(100 + gap_);
  const std::uint32_t similar = byGap == lastByGap_.end() ? lastAddress_ : byGap->second;
  const uint64_t word = wordBefore(position, 1);
  const auto addAround = [&](std::uint32_t center, uint64_t origin, std::int64_t back, std::int64_t ahead) {
    const std::int64_t middle = std::lower_bound(things_.begin(), things_.end(), center) - things_.begin();
    for (std::int64_t i = middle - back; i <= middle + ahead; ++i) {
      if (i < 0 || i >= static_cast<std::int64_t>(things_.size())) continue;
      const std::uint32_t thing = things_[static_cast<std::size_t>(i)];
      if (std::find(candidates_.begin(), candidates_.end(), thing + layout_.imageBase) != candidates_.end())
        continue;
      const uint64_t step = hashOf({origin, static_cast<uint64_t>(i - middle)}),
                     isMentioned = tables_.contains(thing + layout_.imageBase);
      const uint64_t distance = signedDistance((std::int64_t{thing} - center) / 4, 40);
      // A code reference may point into zero-filled virtual memory.
      const uint64_t firstByte = thing < outline_.size() ? outline_[thing] : 0;
      candidates_.push_back(thing + layout_.imageBase);
      features_.insert(features_.end(), {
                                            hashOf({step, gap_}),
                                            hashOf({step, gap_, functionHistory_ & 7}),
                                            hashOf({step, gap_, isMentioned}),
                                            hashOf({origin, distance, gap_}),
                                            hashOf({step, word}),
                                            hashOf({step, isMentioned, functionHistory_ & 1}),
                                            hashOf({step, firstByte, gap_}),
                                        });
    }
  };
  enum Origin : uint64_t { kLast, kSimilar, kHere };
  addAround(lastAddress_, kLast, 2, 6);
  addAround(similar, kSimilar, 2, 6);
  addAround(position, kHere, 2, 8);
  addressCandidates_.describe(candidates_, features_, 32, gap_ * 2 + (functionHistory_ & 1));
  addressCandidates_.begin();
}

std::uint32_t DataCoder::codeAddress(std::uint32_t position, std::uint32_t address) {
  describeAddresses(position);
  const std::uint32_t whole = address + layout_.imageBase, step = lastByGap_[200 + gap_],
                      stepHere = lastByGap_[300 + gap_];
  const uint64_t word = wordBefore(position, 1), last = lastAddress_;
  std::uint32_t result = 0;
  for (int i = 3; i >= 0; --i) {
    const uint64_t s = hashOf({result, static_cast<uint64_t>(i)});
    const auto guess = [&](std::uint32_t value) -> Guess {
      if (i < 3 && value >> (8 * i + 8) != result) return {};
      return {static_cast<int>(value >> (8 * i) & 0xFF), gap_};
    };
    result = result << 8 |
             coder_.code(address_, whole >> (8 * i) & 0xFF,
                         {.contexts = {s, hashOf({s, last}), hashOf({s, gap_}), hashOf({s, word}),
                                       hashOf({s, last, gap_}), hashOf({s, position >> 8}),
                                       hashOf({s, functionHistory_ & 0xFF})},
                          .guesses = {guess(lastAddress_ + layout_.imageBase + step),
                                      guess(position + layout_.imageBase + stepHere),
                                      guess(lastAddress_ + layout_.imageBase)},
                          .sets = {static_cast<std::size_t>(i), gap_ * 16 + (functionHistory_ & 0xF)}});
  }
  result -= layout_.imageBase;
  lastByGap_[200 + gap_] = result - lastAddress_;
  lastByGap_[300 + gap_] = result - position;
  lastByGap_[100 + gap_] = result;
  lastAddress_ = result;
  return result;
}

}  // namespace silpack::ooffice
