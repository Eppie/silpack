#include "files/samba/header_list.h"

#include <algorithm>
#include <array>
#include <span>
#include <string>
#include <string_view>

#include "core/hash.h"
#include "core/input/tar.h"

namespace silpack::samba {
namespace {

// Where the numbers are in a header, in octal. A zero comes after each.
struct Field {
  std::size_t start;
  std::size_t digits;
};
constexpr Field kMode = {100, 7};
constexpr Field kSize = {124, 11};
constexpr Field kTime = {136, 11};
constexpr Field kChecksum = {148, 6};
constexpr std::size_t kChecksumField = 8;  // bytes
constexpr std::size_t kType = 156;

std::uint64_t readOctal(ByteView header, Field field) {
  std::uint64_t number = 0;
  for (const std::uint8_t digit : header.subspan(field.start, field.digits)) number = number * 8 + (digit & 7u);
  return number;
}
void writeOctal(std::span<std::uint8_t> header, Field field, std::uint64_t number) {
  for (std::size_t i = field.digits; i-- > 0; number /= 8) header[field.start + i] = static_cast<std::uint8_t>('0' + number % 8);
}

/// Cuts off everything after the last folder that `path` is in.
std::string_view folderOf(std::string_view path) {
  if (path.ends_with('/')) path.remove_suffix(1);
  return path.substr(0, path.rfind('/') + 1);
}

}  // namespace

HeaderList splitHeaders(ByteView headers) {
  HeaderList list;
  list.first.assign(headers.begin(), headers.begin() + static_cast<std::ptrdiff_t>(std::min(headers.size(), kTarBlock)));
  std::string_view folder;
  for (; headers.size() >= kTarBlock; headers = headers.subspan(kTarBlock)) {
    std::string_view name(reinterpret_cast<const char*>(headers.data()), kTarNameLength);
    name = name.substr(0, name.find('\0'));
    for (; !name.starts_with(folder); folder = folderOf(folder)) list.names.push_back('<');
    const std::string_view rest = name.substr(folder.size());
    list.names.insert(list.names.end(), rest.begin(), rest.end());
    list.names.push_back('\n');
    if (name.ends_with('/')) folder = name;
    list.numbers.push_back({readOctal(headers, kMode), readOctal(headers, kSize), readOctal(headers, kTime)});
  }
  return list;
}

Bytes joinHeaders(const HeaderList& list) {
  Bytes headers;
  std::string folder;
  auto next = list.names.begin();
  for (const HeaderList::Numbers& numbers : list.numbers) {
    for (; next != list.names.end() && *next == '<'; ++next) folder.resize(folderOf(folder).size());
    const auto end = std::find(next, list.names.end(), std::uint8_t{'\n'});
    std::string name = folder + std::string(next, end);
    next = end == list.names.end() ? end : end + 1;
    name.resize(std::min(name.size(), kTarNameLength));
    const bool isFolder = name.ends_with('/');
    if (isFolder) folder = name;

    Bytes header = list.first;
    header.resize(kTarBlock);
    std::fill_n(header.begin(), kTarNameLength, std::uint8_t{0});
    std::ranges::copy(name, header.begin());
    writeOctal(header, kMode, numbers.mode);
    writeOctal(header, kSize, numbers.size);
    writeOctal(header, kTime, numbers.time);
    header[kType] = isFolder ? '5' : '0';
    // The checksum is the sum of all bytes, with spaces in place of the checksum.
    std::fill_n(header.begin() + kChecksum.start, kChecksumField, std::uint8_t{' '});
    std::uint64_t sum = 0;
    for (const std::uint8_t byte : header) sum += byte;
    writeOctal(header, kChecksum, sum);
    header[kChecksum.start + kChecksum.digits] = 0;
    headers.insert(headers.end(), header.begin(), header.end());
  }
  return headers;
}

void codeNumbers(SymbolCoder& coder, HeaderList& list) {
  NumberModel modes, sizes, times;
  SymbolModel timeKinds({.bits = 2, .contexts = 3, .tableBits = 12});
  // The time may be the same as before, a little later than the latest so far, or one that
  // occurred earlier. The last of these to be used are first.
  enum TimeKind : std::uint32_t { kSame, kLater, kEarlierOne, kNew };
  std::vector<std::uint64_t> earlier;
  HeaderList::Numbers last;
  std::uint64_t latest = 0;
  std::array<std::uint32_t, 2> lastKinds{};

  auto next = list.names.begin();
  for (HeaderList::Numbers& numbers : list.numbers) {
    const auto end = std::find(next, list.names.end(), std::uint8_t{'\n'});
    const std::string name(next, end);
    next = end == list.names.end() ? end : end + 1;
    std::uint64_t ending = 0;  // of the name, from its last period
    for (const char c : std::string_view(name).substr(std::min(name.rfind('.'), name.size() - 1))) ending = hashOf({ending, static_cast<std::uint8_t>(c)});
    if (name.ends_with('/')) ending = 1;

    const auto code = [&](NumberModel& model, std::uint64_t& number, std::uint64_t context1, std::uint64_t context2) {
      number = static_cast<std::uint64_t>(model.code(coder, static_cast<std::int64_t>(number), context1, context2));
    };
    code(modes, numbers.mode, ending, hashOf({ending, last.mode}));
    code(sizes, numbers.size, ending, hashOf({ending, static_cast<std::uint64_t>(std::bit_width(last.size))}));

    const auto found = std::ranges::find(earlier, numbers.time);
    std::uint32_t kind = numbers.time == last.time                                     ? kSame
                         : numbers.time > latest && numbers.time - latest < 16         ? kLater
                         : found != earlier.end()                                      ? kEarlierOne
                                                                                       : kNew;
    kind = coder.code(timeKinds, kind, {hashOf({lastKinds[0], lastKinds[1]}), hashOf({ending, lastKinds[0]}), hashOf({last.time == latest, lastKinds[0]})});
    lastKinds = {kind, lastKinds[0]};
    if (kind == kSame) numbers.time = last.time;
    if (kind == kLater) numbers.time = latest + static_cast<std::uint64_t>(times.code(coder, static_cast<std::int64_t>(numbers.time - latest), 1));
    if (kind == kEarlierOne) {
      const auto place = static_cast<std::size_t>(times.code(coder, found - earlier.begin(), 2));
      numbers.time = earlier[place];
      earlier.erase(earlier.begin() + static_cast<std::ptrdiff_t>(place));
    }
    if (kind == kNew) numbers.time = latest - static_cast<std::uint64_t>(times.code(coder, static_cast<std::int64_t>(latest - numbers.time), 3));
    if (kind != kSame) earlier.insert(earlier.begin(), numbers.time);
    latest = std::max(latest, numbers.time);
    last = numbers;
  }
}

}  // namespace silpack::samba
