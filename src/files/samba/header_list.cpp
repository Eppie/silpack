#include "files/samba/header_list.h"

#include <algorithm>
#include <array>
#include <bit>
#include <span>
#include <stdexcept>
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
  for (const std::uint8_t digit : header.subspan(field.start, field.digits))
    number = number * 8 + (digit & 7u);
  return number;
}
void writeOctal(std::span<std::uint8_t> header, Field field, std::uint64_t number) {
  for (std::size_t i = field.digits; i-- > 0; number /= 8)
    header[field.start + i] = static_cast<std::uint8_t>('0' + number % 8);
  if (number != 0) throw std::runtime_error("Samba tar number does not fit its field");
}

std::string_view takeName(std::string_view& names) {
  const auto end = names.find('\n');
  if (end == std::string_view::npos || end == 0) throw std::runtime_error("missing Samba file name");
  const auto name = names.substr(0, end);
  names.remove_prefix(end + 1);
  return name;
}

/// Cuts off everything after the last folder that `path` is in.
std::string_view folderOf(std::string_view path) {
  if (path.ends_with('/')) path.remove_suffix(1);
  return path.substr(0, path.rfind('/') + 1);
}

}  // namespace

HeaderList splitHeaders(ByteView headers) {
  if (headers.size() % kTarBlock != 0) throw std::runtime_error("incomplete Samba tar header");
  HeaderList list;
  list.first.assign(headers.begin(),
                    headers.begin() + static_cast<std::ptrdiff_t>(std::min(headers.size(), kTarBlock)));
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
  if (!list.first.empty() && list.first.size() != kTarBlock)
    throw std::runtime_error("invalid Samba header template");
  Bytes headers;
  std::string folder;
  std::string_view names(reinterpret_cast<const char*>(list.names.data()), list.names.size());
  for (const HeaderList::Numbers& numbers : list.numbers) {
    auto rest = takeName(names);
    while (rest.starts_with('<')) {
      if (folder.empty()) throw std::runtime_error("invalid Samba folder reference");
      folder.resize(folderOf(folder).size());
      rest.remove_prefix(1);
    }
    if ((folder.empty() && rest.empty()) || rest.size() > kTarNameLength - folder.size() ||
        rest.find('\0') != std::string_view::npos)
      throw std::runtime_error("invalid Samba file name");
    const std::string name = folder + std::string(rest);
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
  if (!names.empty()) throw std::runtime_error("extra Samba file names");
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

  std::string_view names(reinterpret_cast<const char*>(list.names.data()), list.names.size());
  for (HeaderList::Numbers& numbers : list.numbers) {
    const auto name = takeName(names);
    std::uint64_t ending = 0;  // of the name, from its last period
    for (const char c : name.substr(std::min(name.rfind('.'), name.size() - 1)))
      ending = hashOf({ending, static_cast<std::uint8_t>(c)});
    if (name.ends_with('/')) ending = 1;

    const auto code = [&](NumberModel& model, std::uint64_t& number, std::uint64_t context1,
                          std::uint64_t context2) {
      number = static_cast<std::uint64_t>(
          model.code(coder, static_cast<std::int64_t>(number), context1, context2));
    };
    code(modes, numbers.mode, ending, hashOf({ending, last.mode}));
    code(sizes, numbers.size, ending,
         hashOf({ending, static_cast<std::uint64_t>(std::bit_width(last.size))}));

    const auto found = std::ranges::find(earlier, numbers.time);
    std::uint32_t kind = numbers.time == last.time                             ? kSame
                         : numbers.time > latest && numbers.time - latest < 16 ? kLater
                         : found != earlier.end()                              ? kEarlierOne
                                                                               : kNew;
    kind = coder.code(timeKinds, kind,
                      {hashOf({lastKinds[0], lastKinds[1]}), hashOf({ending, lastKinds[0]}),
                       hashOf({last.time == latest, lastKinds[0]})});
    lastKinds = {kind, lastKinds[0]};
    if (kind == kSame) numbers.time = last.time;
    if (kind == kLater) {
      const auto delta = times.code(coder, static_cast<std::int64_t>(numbers.time - latest), 1);
      if (delta < 1 || delta >= 16) throw std::runtime_error("invalid Samba timestamp increment");
      numbers.time = latest + static_cast<std::uint64_t>(delta);
    }
    if (kind == kEarlierOne) {
      const auto place = times.code(coder, found - earlier.begin(), 2);
      if (place < 0 || static_cast<std::uint64_t>(place) >= earlier.size())
        throw std::runtime_error("invalid Samba timestamp reference");
      numbers.time = earlier[static_cast<std::size_t>(place)];
      earlier.erase(earlier.begin() + static_cast<std::ptrdiff_t>(place));
    }
    if (kind == kNew) {
      const auto delta = times.code(coder, static_cast<std::int64_t>(latest - numbers.time), 3);
      numbers.time = latest - static_cast<std::uint64_t>(delta);
    }
    if (numbers.time >= (std::uint64_t{1} << (3 * kTime.digits)))
      throw std::runtime_error("invalid Samba timestamp");
    if (kind != kSame) earlier.insert(earlier.begin(), numbers.time);
    latest = std::max(latest, numbers.time);
    last = numbers;
  }
  if (!names.empty()) throw std::runtime_error("extra Samba file names");
}

}  // namespace silpack::samba
