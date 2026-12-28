#include "files/xml/member_order.h"

#include <algorithm>
#include <array>
#include <stdexcept>
#include <string_view>

#include "core/input/tar.h"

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

}  // namespace silpack::xml
