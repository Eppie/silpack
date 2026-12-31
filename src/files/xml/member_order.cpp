#include "files/xml/member_order.h"

#include <algorithm>
#include <array>
#include <map>
#include <stdexcept>
#include <string_view>

#include "core/input/tar.h"
#include "files/xml/tpc_data.h"
#include "files/xml/xml_state.h"

namespace silpack::xml {
namespace {

constexpr std::size_t kMembers = 21;
using Order = std::array<std::string_view, kMembers>;

constexpr Order kOriginalOrder = {
    "elts.xml",     "pcc1.xml",   "pcc2.xml",   "pcc3.xml", "play1.xml", "play2.xml", "play3.xml",
    "sprot.xml",    "stats1.xml", "stats2.xml", "tal1.xml", "tal2.xml",  "tal3.xml",  "tpc.xml",
    "treebank.xml", "w3c1.xml",   "w3c2.xml",   "w3c3.xml", "w3c4.xml",  "w3c5.xml",  "weblog.xml"};

// The English text comes first, where the model still has the most to learn from it. The
// specifications go before the plays because they cover more kinds of markup.
constexpr Order kCodedOrder = {"w3c1.xml",  "w3c2.xml",     "w3c3.xml",   "w3c4.xml", "w3c5.xml", "play1.xml",
                               "play2.xml", "play3.xml",    "elts.xml",   "pcc1.xml", "pcc2.xml", "pcc3.xml",
                               "sprot.xml", "stats1.xml",   "stats2.xml", "tal1.xml", "tal2.xml", "tal3.xml",
                               "tpc.xml",   "treebank.xml", "weblog.xml"};

static_assert(std::ranges::is_permutation(kOriginalOrder, kCodedOrder));

bool hasOrder(const TarArchive& archive, const Order& order) {
  return std::equal(archive.members.begin(), archive.members.end(), order.begin(), order.end(),
                    [](const TarMember& member, std::string_view name) { return member.name == name; });
}

// `archive` must have the members of `order`, in any order.
Bytes rebuildInOrder(const TarArchive& archive, const Order& order) {
  TarArchive result{.members = {}, .rest = archive.rest};
  for (const std::string_view name : order) {
    result.members.push_back(*std::find_if(archive.members.begin(), archive.members.end(),
                                           [&](const TarMember& m) { return m.name == name; }));
  }
  return buildTar(result);
}

}  // namespace

std::optional<Bytes> reorderMembers(ByteView tar) {
  const auto archive = parseTar(tar);
  if (!archive || !hasOrder(*archive, kOriginalOrder)) return std::nullopt;
  return rebuildInOrder(*archive, kCodedOrder);
}

Bytes restoreMemberOrder(ByteView tar) {
  const auto archive = parseTar(tar);
  if (!archive || !hasOrder(*archive, kCodedOrder)) throw std::runtime_error("unexpected XML tar members");
  return rebuildInOrder(*archive, kOriginalOrder);
}

namespace {

// The second baseball document declares the desired child order in its DTD.
// Read just the flat, comma-separated list used here. A different grammar, a
// different source layout or even a one-byte difference can use the plain path.
using Names = std::vector<std::string_view>;
constexpr std::string_view kPlayer = "<PLAYER>";
constexpr char kProjected = '\1';

Names playerFields(std::string_view document) {
  constexpr std::string_view declaration = "<!ELEMENT PLAYER (";
  const auto start = document.find(declaration);
  if (start == document.npos) return {};
  document.remove_prefix(start + declaration.size());
  const auto end = document.find(')');
  if (end == document.npos || end > 4096) return {};
  document = document.substr(0, end);
  Names names;
  while (!document.empty()) {
    const auto comma = document.find(',');
    auto name = trimmed(document.substr(0, comma));
    if (name.ends_with('?')) name.remove_suffix(1);
    if (name.empty() || name.find_first_not_of("ABCDEFGHIJKLMNOPQRSTUVWXYZ_") != name.npos ||
        names.size() == 64 || std::ranges::find(names, name) != names.end())
      return {};
    names.push_back(name);
    if (comma == document.npos) break;
    document.remove_prefix(comma + 1);
  }
  return names;
}

// Both documents list the same players in the same order. Parse one flat
// subtree of the first document, then emit the selected children in DTD order.
std::string projectNext(std::string_view& source, const Names& order) {
  const auto start = source.find(kPlayer);
  if (start == source.npos) return {};
  source.remove_prefix(start + kPlayer.size());
  std::map<std::string_view, std::string_view> fields;
  while (!source.starts_with("</PLAYER>")) {
    if (!source.starts_with('<') || fields.size() == 64) return {};
    const auto end = source.find('>');
    if (end == source.npos || end <= 1 || end > 128) return {};
    const auto name = source.substr(1, end - 1);
    source.remove_prefix(end + 1);
    const auto next = source.find('<');
    if (next == source.npos || next > 65536) return {};
    const auto value = trimmed(source.substr(0, next));
    const auto closing = "</" + std::string(name) + ">";
    if (!source.substr(next).starts_with(closing) || !fields.emplace(name, value).second) return {};
    source.remove_prefix(next + closing.size());
  }
  source.remove_prefix(std::string_view("</PLAYER>").size());
  std::string result(kPlayer);
  for (const auto name : order) {
    const auto field = fields.find(name);
    if (field == fields.end()) continue;
    // The second layout only reports runs and home runs for batters.
    if (fields.contains("INNINGS") && (name == "RUNS" || name == "HOME_RUNS")) continue;
    result.append("<").append(name).append(">").append(field->second).append("</").append(name).append(">");
  }
  return result + "</PLAYER>";
}

// Change only octal digits already present in the size field. The spacing,
// checksum and original block padding are preserved for the inverse.
bool setContentSize(Bytes& header, std::size_t size) {
  for (std::size_t i = 136; i > 124;) {
    auto& digit = header[--i];
    if (digit < '0' || digit > '7') continue;
    digit = static_cast<std::uint8_t>('0' + size % 8);
    size /= 8;
  }
  return size == 0;
}

std::string_view content(const TarMember& member) {
  const auto bytes = member.bytes.subspan(kTarBlock, tarContentSize(member.bytes));
  return {reinterpret_cast<const char*>(bytes.data()), bytes.size()};
}

// Replace a member's text and change its size without touching the header
// formatting, the checksum or the original padding. The caller changes the
// length by whole blocks only. Pointers into the archive are invalidated.
bool replaceContent(Bytes& tar, const TarMember& member, const std::string& replacement) {
  Bytes header(member.bytes.begin(), member.bytes.begin() + kTarBlock);
  if (!setContentSize(header, replacement.size())) return false;
  const auto offset = member.bytes.data() - tar.data();
  const auto oldSize = static_cast<std::ptrdiff_t>(content(member).size());
  const auto newSize = static_cast<std::ptrdiff_t>(replacement.size());
  const auto body = std::copy(header.begin(), header.end(), tar.begin() + offset);
  std::copy_n(replacement.begin(), std::min(oldSize, newSize), body);
  if (oldSize > newSize) {
    tar.erase(body + newSize, body + oldSize);
  } else {
    tar.insert(body + oldSize, replacement.begin() + oldSize, replacement.end());
  }
  return true;
}

constexpr std::array<std::string_view, 5> kShortened = {"tal1.xml", "tal2.xml", "tal3.xml", "stats1.xml",
                                                        "tpc.xml"};
static_assert(kShortened.size() == kMemberFlags);

// The stat fields are flat. Keep each field name for the numeric models,
// but let </> stand for the matching end tag. Check the inverse before use.
std::string rewriteFields(std::string_view text, bool expand, std::size_t limit) {
  if (text.size() > limit) return {};
  std::size_t remaining = limit - text.size();
  std::string result;
  result.reserve(text.size());
  bool player = false;
  std::size_t start = 0;
  while (true) {
    const auto at = text.find('<', start);
    if (at == text.npos) break;
    start = at + 1;
    const auto tag = text.substr(at);
    if (tag.starts_with(kPlayer)) {
      player = true;
      continue;
    }
    if (tag.starts_with("</PLAYER>")) player = false;
    if (!player) continue;
    const auto end = text.find_first_not_of("ABCDEFGHIJKLMNOPQRSTUVWXYZ_", start);
    if (end == text.npos || end == start || end - start > 128 || text[end] != '>') continue;
    const auto name = text.substr(start, end - start);
    const auto close = text.find_first_of("<>", end + 1);
    if (close == text.npos || !text.substr(close).starts_with("</")) continue;
    const auto tail = text.substr(close + 2);
    if (expand) {
      if (!tail.starts_with('>')) continue;
      if (name.size() > remaining) return {};
      remaining -= name.size();
    } else if (!tail.starts_with(name) || !tail.substr(name.size()).starts_with('>')) {
      continue;
    }
    result.append(text.substr(0, close + 2));
    if (expand) result.append(name);
    text.remove_prefix(close + 2 + (expand ? 0 : name.size()));
    start = 0;
  }
  result.append(text);
  return result;
}

// Many leaves in the typed assembly trees are written <Eax></Eax>. Use
// the equivalent <Eax/> internally. Preserve the existing <unit/> form.
// This is a lexical rewrite. The encoder checks its exact inverse before
// accepting it, including on files with unexpected self-closing elements.
std::string rewriteLeaves(std::string_view text, bool expand, std::size_t limit) {
  if (text.size() > limit) return {};
  std::size_t remaining = limit - text.size();
  std::string result;
  result.reserve(text.size());
  std::size_t start = 0;
  while (true) {
    const auto at = text.find('<', start);
    if (at == text.npos) break;
    start = at + 1;
    auto end = start;
    while (end < text.size()) {
      const char c = text[end];
      if ((c < 'A' || c > 'Z') && (c < 'a' || c > 'z') && (c < '0' || c > '9') && c != '_') break;
      ++end;
    }
    const auto name = text.substr(start, end - start);
    if (name.empty() || name == "unit") continue;
    const auto after = text.substr(end);
    std::size_t length = 2;
    if (expand) {
      if (!after.starts_with("/>")) continue;
      if (name.size() + 2 > remaining) return {};
      remaining -= name.size() + 2;
    } else {
      if (!after.starts_with("></") || !after.substr(3).starts_with(name) ||
          !after.substr(3 + name.size()).starts_with('>'))
        continue;
      length = 4 + name.size();
    }
    result.append(text.substr(0, end));
    if (expand) {
      result.append("></").append(name).append(">");
    } else {
      result.append("/>");
    }
    text.remove_prefix(end + length);
    start = 0;
  }
  result.append(text);
  return result;
}

auto memberRewrite(std::string_view name) {
  if (name == "stats1.xml") return rewriteFields;
  if (name == "tpc.xml") return rewriteOrders;
  return rewriteLeaves;
}

}  // namespace

std::size_t compactPlayers(Bytes& tar) {
  const auto archive = parseTar(tar);
  if (!archive || !hasOrder(*archive, kCodedOrder)) return 0;
  const auto& members = archive->members;
  const auto& second = *std::ranges::find(members, "stats2.xml", &TarMember::name);
  auto source = content(*std::ranges::find(members, "stats1.xml", &TarMember::name));
  auto text = content(second);
  const auto size = text.size();
  const auto order = playerFields(text.substr(0, text.find(kPlayer)));
  if (order.empty() || text.find(kProjected) != text.npos || text.find('\0') != text.npos) return 0;

  std::string packed;
  while (true) {
    const auto start = text.find(kPlayer);
    if (start == text.npos) break;
    packed.append(text.substr(0, start));
    text.remove_prefix(start);
    const auto player = projectNext(source, order);
    if (player.empty() || !text.starts_with(player)) return 0;
    text.remove_prefix(player.size());
    packed += kProjected;
  }
  packed.append(text);
  const auto blocks = (size - packed.size()) / kTarBlock;
  if (!blocks) return 0;
  packed.resize(size - blocks * kTarBlock, '\0');
  return replaceContent(tar, second, packed) ? blocks : 0;
}

void expandPlayers(Bytes& tar, std::size_t blocks) {
  if (!blocks) return;
  const auto archive = parseTar(tar);
  const std::runtime_error invalid("invalid XML player projection");
  if (!archive || !hasOrder(*archive, kCodedOrder) || blocks > (tar.max_size() - tar.size()) / kTarBlock)
    throw invalid;
  const auto& members = archive->members;
  const auto& second = *std::ranges::find(members, "stats2.xml", &TarMember::name);
  auto source = content(*std::ranges::find(members, "stats1.xml", &TarMember::name));
  auto text = content(second);
  const auto shorter = text.size();
  const auto size = shorter + blocks * kTarBlock;
  while (text.ends_with('\0')) text.remove_suffix(1);
  if (shorter - text.size() >= kTarBlock) throw invalid;
  const auto order = playerFields(text.substr(0, text.find(kProjected)));
  if (order.empty()) throw invalid;
  std::string expanded;
  while (true) {
    const auto start = text.find(kProjected);
    if (start == text.npos) break;
    const auto player = projectNext(source, order);
    if (player.empty() || start + player.size() > size - expanded.size()) throw invalid;
    expanded.append(text.substr(0, start)).append(player);
    text.remove_prefix(start + 1);
  }
  if (text.size() != size - expanded.size()) throw invalid;
  expanded.append(text);
  if (!replaceContent(tar, second, expanded)) throw invalid;
}

unsigned compactLeaves(Bytes& tar) {
  unsigned mask = 0;
  for (std::size_t i = 0; i < kShortened.size(); ++i) {
    const auto archive = parseTar(tar);
    if (!archive || !hasOrder(*archive, kCodedOrder)) break;
    const auto& member = *std::ranges::find(archive->members, kShortened[i], &TarMember::name);
    const auto rewrite = memberRewrite(kShortened[i]);
    const auto original = content(member);
    if (original.find('\0') != original.npos) continue;
    auto packed = rewrite(original, false, original.size());
    if (packed.empty() || packed.size() >= original.size()) continue;
    const auto blocks = (original.size() - packed.size()) / kTarBlock;
    if (!blocks || rewrite(packed, true, original.size()) != original) continue;
    packed.resize(original.size() - blocks * kTarBlock, '\0');
    if (replaceContent(tar, member, packed)) mask |= 1u << i;
  }
  return mask;
}

void expandLeaves(Bytes& tar, unsigned mask, std::size_t limit) {
  const std::runtime_error invalid("invalid XML empty element encoding");
  for (std::size_t i = 0; i < kShortened.size(); ++i) {
    if (!(mask & (1u << i))) continue;
    const auto archive = parseTar(tar);
    if (!archive || !hasOrder(*archive, kCodedOrder)) throw invalid;
    const auto& member = *std::ranges::find(archive->members, kShortened[i], &TarMember::name);
    const auto rewrite = memberRewrite(kShortened[i]);
    auto text = content(member);
    const auto shorter = text.size();
    while (text.ends_with('\0')) text.remove_suffix(1);
    if (shorter - text.size() >= kTarBlock) throw invalid;
    if (tar.size() > limit) throw invalid;
    const auto expanded = rewrite(text, true, limit - tar.size() + shorter);
    if (expanded.size() <= shorter || (expanded.size() - shorter) % kTarBlock ||
        !replaceContent(tar, member, expanded))
      throw invalid;
  }
}

}  // namespace silpack::xml
