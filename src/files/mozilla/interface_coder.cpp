#include "files/mozilla/interface_coder.h"

#include <algorithm>
#include <string_view>
#include <utility>

#include "core/hash.h"

namespace silpack::mozilla {
namespace {

using std::uint32_t;
using std::uint64_t;
using std::uint8_t;

// What codeFact() is about.
enum Fact : uint64_t {
  kDescribed,
  kInterfaceFlags,
  kMethodFlags,
  kRepeats,
  kCount,
  kParameterFlags,
  kConstantType,
  kType,  // followed by its details, so this has to be the last one
};
constexpr std::size_t kFacts = kType + 3;

// What codeCount() is about.
enum Count : uint64_t { kInterfaces, kParent, kMethods, kConstants, kConstantValue };

bool isUpper(uint64_t letter) { return letter >= 'A' && letter <= 'Z'; }

/// The last word of a name. Words start with a capital letter.
std::string_view lastWord(std::string_view name) {
  std::size_t start = name.size();
  while (start > 0 && !isUpper(static_cast<uint8_t>(name[start - 1]))) --start;
  return name.substr(start > 0 ? start - 1 : 0);
}

}  // namespace

InterfaceCoder::InterfaceCoder(SymbolCoder& coder)
    : coder_(coder),
      letters_({.name = "letter", .bits = 8, .sets = {256, 64, 256}, .tableBits = 16}),
      facts_({.name = "fact", .bits = 8, .sets = {kFacts}, .tableBits = 14}) {}

uint32_t InterfaceCoder::codeFact(uint32_t value, int guess, std::initializer_list<uint64_t> contexts) {
  const uint64_t about = *contexts.begin();
  const auto context = [&](std::size_t i) {
    return hashOf({about, i, i < contexts.size() ? contexts.begin()[i] : 0});
  };
  facts_.begin({.contexts = {context(1), context(2), context(3), context(4), context(5), context(6)},
                .guesses = {{.value = guess, .situation = static_cast<uint32_t>(about)}},
                .sets = {about}});
  return coder_.codeWith(facts_, value);
}

std::size_t InterfaceCoder::codeCount(std::size_t count, uint64_t about, uint64_t context) {
  return static_cast<std::size_t>(numbers_.code(coder_, static_cast<std::int64_t>(count), about, context));
}

void InterfaceCoder::remember(Past past) {
  past_[1] = std::move(past_[0]);
  past_[0] = std::move(past);
}

void InterfaceCoder::code(TypeLibrary& library) {
  library_ = &library;
  library.interfaces.resize(codeCount(library.interfaces.size(), kInterfaces));
  numberOf_.clear();
  uint64_t described = 0;  // the latest ones
  for (std::size_t i = 0; i < library.interfaces.size(); ++i) {
    TypeLibrary::Interface& interface = library.interfaces[i];
    codeName(interface.name, kInterfaceName, interfaceName_);
    interfaceName_ = interface.name;
    numberOf_[interface.name] = i + 1;
    interface.isDescribed =
        codeFact(interface.isDescribed, -1, {kDescribed, described & 1, described & 7}) != 0;
    described = described << 1 | uint64_t{interface.isDescribed};
  }
  for (TypeLibrary::Interface& interface : library.interfaces) {
    if (interface.isDescribed) codeDescription(interface);
  }
}

void InterfaceCoder::codeDescription(TypeLibrary::Interface& interface) {
  interfaceName_ = interface.name;
  interface.parent = static_cast<std::uint16_t>(codeCount(interface.parent, kParent));
  interface.methods.resize(codeCount(interface.methods.size(), kMethods));
  past_ = {};
  for (TypeLibrary::Method& method : interface.methods) codeMethod(method);
  interface.constants.resize(codeCount(interface.constants.size(), kConstants, interface.methods.empty()));
  past_ = {};
  for (TypeLibrary::Constant& constant : interface.constants) codeConstant(constant);
  interface.flags =
      static_cast<uint8_t>(codeFact(interface.flags, -1, {kInterfaceFlags, interface.methods.size()}));
}

void InterfaceCoder::codeName(std::string& name, NameKind kind, const std::string& previous) {
  constexpr std::size_t kMatchLength = 4;
  std::string result;
  uint64_t whole = 0;                             // hash of the name so far
  uint64_t word = 0, before = 0, beforeThat = 0;  // the same for its latest words
  std::size_t wordLength = 0;
  bool agrees = true;                        // with the previous name, so far
  std::size_t matched = 0, matchLength = 0;  // where the same letters occurred before, if not 0
  while (true) {
    const auto letterAgo = [&](std::size_t age) -> uint64_t {
      return result.size() < age ? 0 : static_cast<uint8_t>(result[result.size() - age]);
    };
    const uint64_t expected =
        result.size() < previous.size() ? static_cast<uint8_t>(previous[result.size()]) : 0;
    const uint64_t last1 = letterAgo(1), last2 = last1 | letterAgo(2) << 8,
                   last3 = last2 | letterAgo(3) << 16;
    const uint64_t last4 = last3 | letterAgo(4) << 24,
                   last6 = last4 | letterAgo(5) << 32 | letterAgo(6) << 40;
    const std::size_t length = std::min<std::size_t>(result.size(), 15);
    const int guess = matched > 0 ? static_cast<uint8_t>(text_[matched]) : -1;
    letters_.begin(
        {.contexts = {hashOf({kind, last2}), word, hashOf({kind, whole}), hashOf({last1, kind, length == 0}),
                      last3, last4, last6, hashOf({word, before}), hashOf({word, before, beforeThat}),
                      hashOf({kind, expected, agrees, last1}), hashOf({whole, hashText(previous)}),
                      hashOf({word, hashText(interfaceName_)}), hashOf({kind, length, wordLength, last1})},
         .guesses = {{.value = guess,
                      .situation = static_cast<uint32_t>(std::min<std::size_t>(matchLength, 31))},
                     {.value = static_cast<int>(expected),
                      .situation = static_cast<uint32_t>(kind * 32 + agrees * 16 + length)}},
         .sets = {last1, kind * 16 + length, agrees ? expected : 0}});
    const auto letter = static_cast<uint8_t>(coder_.codeWith(
        letters_, result.size() < name.size() ? static_cast<uint8_t>(name[result.size()]) : 0u));
    agrees = agrees && letter == expected;
    if (guess == letter) {
      ++matched;
      ++matchLength;
    } else {
      matched = matchLength = 0;
    }
    text_.push_back(static_cast<char>(letter));
    if (letter == 0) break;
    result.push_back(static_cast<char>(letter));
    whole = hashOf({whole, letter});

    if (result.size() >= kMatchLength) {
      std::size_t& seen = lastSeen_[hashText(std::string_view(result).substr(result.size() - kMatchLength))];
      if (matched == 0 && seen > 0) {
        matched = seen;
        matchLength = kMatchLength;
      }
      seen = text_.size();
    }
    if ((isUpper(letter) && !isUpper(last1)) || letter == '_') {
      beforeThat = std::exchange(before, std::exchange(word, 0));
      wordLength = 0;
    }
    // The first word of a method starts with a small letter, but would not elsewhere.
    word = hashOf({word, isUpper(letter) && kind != kConstantName ? letter - uint64_t{'A'} + 'a' : letter});
    ++wordLength;
  }
  name = result;
}

void InterfaceCoder::codeMethod(TypeLibrary::Method& method) {
  const Past& last = past_[0];
  method.flags = static_cast<uint8_t>(codeFact(
      method.flags, -1,
      {kMethodFlags, last.flags, hashOf({last.flags, past_[1].flags}), hashOf({last.flags, last.types})}));
  // What can be set can usually be read, too, and that comes first.
  const bool mayRepeat = (method.flags & kIsSetter) != 0 && (last.flags & kIsGetter) != 0;
  if (mayRepeat && codeFact(method.name == last.name, -1, {kRepeats}) != 0) {
    method.name = last.name;
  } else {
    codeName(method.name, kMethodName, last.name);
  }
  codeParameters(method);
}

void InterfaceCoder::codeParameters(TypeLibrary::Method& method) {
  const auto known = methods_.find(method.name);
  const uint64_t before = known == methods_.end() ? 0 : hashOf({known->second.flags, known->second.types});
  const uint64_t accessor = method.flags & (kIsGetter | kIsSetter);
  const uint64_t fromGetter = accessor == kIsSetter ? past_[0].types : 0;
  const uint64_t name = hashText(method.name);
  const std::size_t others = codeFact(static_cast<uint32_t>(method.parameters.size() - 1), -1,
                                      {kCount, accessor, before, hashOf({past_[0].types, past_[0].flags}),
                                       hashText(method.name.substr(0, 3))});
  method.parameters.resize(others + 1);
  uint64_t types = 0, last = 0, beforeLast = 0;
  for (std::size_t i = 0; i <= others; ++i) {
    TypeLibrary::Parameter& parameter = method.parameters[i];
    const std::size_t left = others - i;
    const uint64_t place = hashOf({accessor, left == 0});
    parameter.flags = static_cast<uint8_t>(
        codeFact(parameter.flags, -1,
                 {kParameterFlags, place, hashOf({place, last}), hashOf({place, before, types}),
                  hashOf({place, left, last}), hashOf({place, last, beforeLast})}));

    // An interface that was here before is probably here again, though with another number.
    const std::array<uint64_t, 2> similar = {hashOf({name, i}),
                                             hashOf({hashText(lastWord(method.name)), left == 0})};
    int expected = -1;
    for (const uint64_t key : similar) {
      const auto usual = usualInterface_.find(key);
      const auto number = usual == usualInterface_.end() ? numberOf_.end() : numberOf_.find(usual->second);
      if (expected < 0 && number != numberOf_.end()) expected = static_cast<int>(number->second);
    }

    Bytes type;
    uint64_t whole = parameter.flags;
    const auto codeByte = [&](std::size_t detail, int guess) {
      const uint64_t where = hashOf({place, detail, whole});
      const auto byte = static_cast<uint8_t>(
          codeFact(type.size() < parameter.type.size() ? parameter.type[type.size()] : 0u, guess,
                   {kType + detail, where, hashOf({where, last}), hashOf({where, before, types}),
                    hashOf({where, fromGetter, name}), hashOf({where, static_cast<uint64_t>(expected)}),
                    hashOf({where, last, beforeLast, left})}));
      type.push_back(byte);
      whole = hashOf({whole, byte});
      return byte;
    };
    uint8_t kind = 0;
    do {
      kind = codeByte(0, -1);
      const bool isInterface = (kind & kTypeMask) == kInterfaceType && expected >= 0;
      const std::size_t details = typeDetails(kind);
      for (std::size_t detail = 1; detail <= details; ++detail)
        codeByte(detail, !isInterface ? -1 : detail == 1 ? expected >> 8 : expected & 0xFF);
      if ((kind & kTypeMask) == kInterfaceType) {
        const std::size_t number = type[type.size() - 2] * std::size_t{256} + type.back();
        if (number > 0 && number <= library_->interfaces.size()) {
          for (const uint64_t key : similar) usualInterface_[key] = library_->interfaces[number - 1].name;
        }
      }
    } while ((kind & kTypeMask) == kArrayType);  // the type of what is in it follows
    parameter.type = std::move(type);
    types = hashOf({types, whole});
    beforeLast = std::exchange(last, whole);
  }
  remember({.name = method.name, .flags = method.flags, .types = types});
  methods_[method.name] = past_[0];
}

void InterfaceCoder::codeConstant(TypeLibrary::Constant& constant) {
  codeName(constant.name, kConstantName, past_[0].name);
  constant.type = static_cast<uint8_t>(codeFact(constant.type, -1, {kConstantType, past_[0].flags}));
  const std::int64_t last = past_[0].value;
  const std::int64_t step = numbers_.code(coder_, std::int64_t{constant.value} - last, kConstantValue,
                                          static_cast<uint64_t>(last - past_[1].value));
  constant.value = static_cast<uint32_t>(last + step);
  remember({.name = constant.name, .flags = constant.type, .value = constant.value});
}

namespace {

using Id = TypeLibrary::Id;

// An id was made from the time, a random number and the address of a network card. The bytes that
// many ids have in common come first.
constexpr std::array<std::size_t, 16> kIdOrder = {8, 9, 10, 11, 12, 13, 14, 15, 6, 7, 4, 5, 0, 1, 2, 3};

/// Programs have the lowest byte of each number first.
Id idFromConstants(ByteView bytes) {
  Id id;
  std::copy_n(bytes.begin(), id.size(), id.begin());
  std::reverse(id.begin(), id.begin() + 4);
  std::reverse(id.begin() + 4, id.begin() + 6);
  std::reverse(id.begin() + 6, id.begin() + 8);
  return id;
}

/// Goes by the few bits that are the same in all ids.
bool looksLikeId(const Id& id) {
  const int version = id[6] >> 4;
  return (id[8] & 0xC0) == 0x80 && version >= 1 && version <= 5;
}

}  // namespace

InterfaceIdCoder::InterfaceIdCoder(SymbolCoder& coder, ByteView constants)
    : coder_(coder),
      bytes_({.name = "id", .bits = 8, .sets = {16 * 8, 16 * 2}, .tableBits = 14, .usesForecast = true}) {
  // Only multiplicities matter in codeId. Deduplicate directly on the
  // original 16 bytes, which contain the same id in a different byte order.
  HashSet<std::string_view> ids;
  for (std::size_t i = 0; i + 16 <= constants.size(); i += 4) {
    const auto bytes = constants.subspan(i, 16);
    const Id id = idFromConstants(bytes);
    if (!looksLikeId(id) || !ids.insert(asText(bytes)).second) continue;
    uint64_t soFar = 0;
    for (const std::size_t place : kIdOrder) {
      idsAfter_[soFar].push_back(id[place]);
      soFar = hashOf({soFar, id[place]});
    }
  }
}

void InterfaceIdCoder::code(TypeLibrary& library) {
  lastId_ = {};
  for (TypeLibrary::Interface& interface : library.interfaces) codeId(interface);
}

void InterfaceIdCoder::codeId(TypeLibrary::Interface& interface) {
  const auto known = idOf_.find(interface.name);
  const Id* const same = known == idOf_.end() ? nullptr : &known->second;
  Id id{};
  uint64_t soFar = 0;
  std::size_t agreed = 0;  // for how many bytes it has been the same as the previous id
  for (std::size_t i = 0; i < kIdOrder.size(); ++i) {
    const std::size_t place = kIdOrder[i];
    // How often each byte comes next among the ids in the constants.
    Array<float> forecast;
    std::size_t candidates = 0;
    if (const auto found = idsAfter_.find(soFar); found != idsAfter_.end()) {
      candidates = found->second.size();
      forecast.resize(256);
      for (const uint8_t byte : found->second) forecast[byte] += 1.0f / static_cast<float>(candidates);
    }
    const std::size_t choice = candidates < 4 ? candidates : candidates < 16 ? 4 : candidates < 256 ? 5 : 6;
    const bool isZero = i > 0 && id == Id{};
    const bool agrees = agreed == i;
    bytes_.begin(
        {.contexts = {hashOf({i, soFar}), hashOf({i, isZero, same != nullptr, interface.isDescribed}),
                      hashOf({i, lastId_[place], agrees}), i},
         .guesses = {{.value = same ? (*same)[place] : -1, .situation = static_cast<uint32_t>(i)},
                     {.value = lastId_[place], .situation = static_cast<uint32_t>(i * 16 + agreed)}},
         .sets = {i * 8 + choice, i * 2 + isZero}},
        forecast);
    id[place] = static_cast<uint8_t>(coder_.codeWith(bytes_, interface.id[place]));
    if (agrees && id[place] == lastId_[place]) ++agreed;
    soFar = hashOf({soFar, id[place]});
  }
  interface.id = idOf_[interface.name] = id;
  if (id != Id{}) lastId_ = id;
}

}  // namespace silpack::mozilla
