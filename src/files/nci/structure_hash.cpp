#include "files/nci/structure_hash.h"

#include <algorithm>
#include <array>
#include <bit>
#include <cstddef>
#include <cstdlib>
#include <span>
#include <string_view>

#include "core/array.h"

namespace silpack::nci {
namespace {

// The largest entry is 3671. Widen to 64 bits before multiplying the entries.
constexpr auto kPrimes = [] {
  std::array<std::uint16_t, 512> primes{};
  std::size_t count = 0;
  for (std::uint16_t n = 2; count < primes.size(); ++n) {
    bool isPrime = true;
    for (std::size_t i = 0; isPrime && i < count && primes[i] * primes[i] <= n; ++i)
      isPrime = n % primes[i] != 0;
    if (isPrime) primes[count++] = n;
  }
  return primes;
}();

std::uint64_t prime(std::size_t index) { return kPrimes[std::min(index, kPrimes.size() - 1)]; }

struct Node {
  int element = 0;
  int charge = 0;
  std::size_t chargePrime = 32;  // which prime number stands for the charge
  struct Link {
    std::size_t to = 0;
    int order = 1;
  };
  Array<Link> links;
};
using Graph = Array<Node>;
using Hashes = Array<std::uint64_t>;

/// Steps of a shift register with feedback from two of its bits.
std::uint64_t advance(std::uint64_t x, int steps) {
  for (; steps > 0; --steps) x = x << 1 | ((x >> 63 ^ x >> 12) & 1);
  return x;
}

/// Between one and four steps. It stops early depending on the last two bits.
std::uint64_t advanceSome(std::uint64_t x) {
  for (std::uint64_t step = 1; step <= 4; ++step) {
    x = advance(x, 1);
    if ((x & 3) < step) break;
  }
  return x;
}

/// Combines values in any order. Equal ones are rotated, so that they don't cancel out.
std::uint64_t combine(Hashes values) {
  std::ranges::sort(values);
  std::uint64_t result = 0;
  int repeats = 0;
  for (std::size_t i = 0; i < values.size(); ++i) {
    repeats = i > 0 && values[i] == values[i - 1] ? repeats + 1 : 0;
    result ^= std::rotl(values[i], repeats % 32);
  }
  return result;
}

/// Lets every atom take in more and more of its surroundings.
Hashes refine(Hashes hashes, const Graph& graph) {
  constexpr int kRounds = 32;
  Hashes next(hashes.size()), around;
  for (int round = 0; round < kRounds; ++round) {
    for (std::size_t i = 0; i < graph.size(); ++i) {
      around.clear();
      for (const auto& link : graph[i].links) around.push_back(hashes[link.to]);
      next[i] = advanceSome(hashes[i]) ^ (around.size() == 1 ? around[0] : combine(around));
    }
    std::swap(hashes, next);
  }
  return hashes;
}

/// What the whole looks like from one of several atoms that look the same.
std::uint64_t viewFrom(std::size_t atom, Hashes hashes, const Graph& graph) {
  constexpr int kRounds = 20;
  hashes[atom] = advance(hashes[atom], 1);
  Hashes next(hashes.size()), around;
  for (int round = 0; round < kRounds; ++round) {
    for (std::size_t i = 0; i < graph.size(); ++i) {
      around.clear();
      for (const auto& link : graph[i].links) around.push_back(hashes[link.to]);
      std::ranges::sort(around);
      next[i] = advance(hashes[i], 3);
      for (std::size_t j = 0; j < around.size();) {
        const std::size_t first = j;
        while (j < around.size() && around[j] == around[first]) ++j;
        next[i] ^= std::rotl(around[first], static_cast<int>((j - first) % 32));
      }
    }
    std::swap(hashes, next);
  }

  // Like combine(), but the two halves of a repeated value are shifted by different amounts.
  std::ranges::sort(hashes);
  std::uint64_t result = 0;
  std::uint32_t k = 1;
  for (std::size_t i = 0; i < hashes.size(); ++i) {
    if (i == 0 || hashes[i] != hashes[i - 1]) {
      k = 1;
      result ^= hashes[i];
      continue;
    }
    const std::uint64_t high = hashes[i] >> 32, low = hashes[i] & 0xFFFFFFFF;
    const std::uint64_t newHigh = high << ((k + 3) % 32) | low >> ((30 - k) % 32);
    const std::uint64_t newLow = low << ((k + 4) % 32) | high >> ((31 - k) % 32);
    result ^= newHigh << 32 | (newLow & 0xFFFFFFFF);
    k += 5;
  }
  return result;
}

/// Whether a formal charge spreads to and from the neighbors of this atom.
bool sharesCharge(const Node& node) {
  const auto isOneOf = [name = elementName(node.element)](std::initializer_list<std::string_view> names) {
    return std::ranges::find(names, name) != names.end();
  };
  const std::size_t links = node.links.size();
  if (isOneOf({"H", "Ga", "In", "Sn", "Cd", "Be", "Ca", "Tl", "Hg"})) return false;
  if (isOneOf({"Zn"}) && node.charge == 0) return false;
  if (isOneOf({"Cr", "Mo"}) && links >= 6) return false;
  if (isOneOf({"Fe"}) && links >= 8) return false;
  const bool onlySingle = std::ranges::all_of(node.links, [](const auto& link) { return link.order == 1; });
  if (isOneOf({"C", "N", "B", "P", "As"}) && links >= 4 && onlySingle)
    return !isOneOf({"N"}) && node.charge != 0;
  return true;
}

/// Picks the primes for the charges. Connected atoms that share a charge get the same one.
void chooseChargePrimes(Graph& graph) {
  Array<bool> visited(graph.size());
  for (std::size_t i = 0; i < graph.size(); ++i) {
    if (graph[i].charge == 0 || visited[i]) continue;
    Array<std::size_t> group = {i};
    visited[i] = true;
    if (sharesCharge(graph[i])) {
      for (std::size_t j = 0; j < group.size(); ++j) {
        for (const auto& link : graph[group[j]].links) {
          if (visited[link.to] || !sharesCharge(graph[link.to])) continue;
          group.push_back(link.to);
          visited[link.to] = true;
        }
      }
    }
    long total = 0;
    for (const std::size_t atom : group) total += graph[atom].charge;
    // Five times the mean charge, rounded. The positive side skips one prime.
    const long size = static_cast<long>(group.size());
    const long distance = (10 * std::abs(total) + size) / (2 * size);
    const long index = total > 0 ? 32 + distance + (distance != 0) : 32 - distance;
    for (const std::size_t atom : group)
      graph[atom].chargePrime = static_cast<std::size_t>(std::max(index, 0L));
  }
}

/// The hash of atoms that are all connected.
std::uint64_t hashOfPart(Graph graph) {
  chooseChargePrimes(graph);
  Hashes hashes;
  for (const Node& node : graph) {
    const auto hydrogens = static_cast<std::size_t>(std::ranges::count_if(
        node.links, [&](const auto& link) { return graph[link.to].element == kHydrogen; }));
    const std::uint64_t high =
        prime(52 + static_cast<std::size_t>(node.element)) * prime(166 + graph.size() % 257);
    const std::uint64_t low =
        (hydrogens ? prime(hydrogens - 1) : 1) * prime(6 + node.links.size()) * prime(node.chargePrime);
    hashes.push_back(high << 32 | low);
  }
  hashes = refine(std::move(hashes), graph);
  const std::uint64_t result = combine(hashes);

  // If hardly any atom is unlike all others, look at the whole from each atom of the rarest kind that
  // there is more than one of.
  Hashes sorted = hashes;
  std::ranges::sort(sorted);
  std::size_t unique = 0, fewest = sorted.size() + 1;
  std::uint64_t rarest = 0;
  for (std::size_t i = 0; i < sorted.size();) {
    const std::size_t first = i;
    while (i < sorted.size() && sorted[i] == sorted[first]) ++i;
    const std::size_t count = i - first;
    unique += count == 1;
    if (count > 1 && count <= fewest) {
      fewest = count;
      rarest = sorted[first];
    }
  }
  if (unique >= 2 || fewest > sorted.size()) return result;
  Hashes views;
  for (std::size_t i = 0; i < hashes.size(); ++i) {
    if (hashes[i] == rarest) views.push_back(viewFrom(i, hashes, graph));
  }
  return result ^ combine(std::move(views));
}

Graph graphOf(const Molecule& molecule) {
  Graph graph(molecule.atoms.size());
  for (std::size_t i = 0; i < graph.size(); ++i) {
    const int code = molecule.atoms[i].charge;
    graph[i].element = molecule.atoms[i].element;
    graph[i].charge = code == 0 ? 0 : 4 - code;
  }
  const auto inside = [&](int atom) { return atom >= 0 && static_cast<std::size_t>(atom) < graph.size(); };
  const auto link = [&](int from, int to, int order) {
    auto& links = graph[static_cast<std::size_t>(from)].links;
    const auto target = static_cast<std::size_t>(to);
    const auto known = std::ranges::find(links, target, &Node::Link::to);
    if (known == links.end())
      links.push_back({target, order});
    else
      known->order = order;
  };
  for (const Bond& bond : molecule.bonds) {
    if (!inside(bond.from) || !inside(bond.to)) continue;
    link(bond.from, bond.to, bond.order);
    link(bond.to, bond.from, bond.order);
  }
  for (const PropertyLine& line : molecule.properties) {
    if (line.kind != PropertyLine::Kind::kCharge) continue;
    for (const auto& entry : line.entries) {
      if (inside(entry.atom)) graph[static_cast<std::size_t>(entry.atom)].charge = entry.value;
    }
  }
  return graph;
}

}  // namespace

std::uint64_t structureHash(const Molecule& molecule) {
  const Graph whole = graphOf(molecule);
  constexpr std::size_t kNone = static_cast<std::size_t>(-1);
  Array<std::size_t> place(whole.size(), kNone);  // of each atom within its part
  Hashes parts;
  for (std::size_t i = 0; i < whole.size(); ++i) {
    if (place[i] != kNone) continue;
    Array<std::size_t> atoms = {i};
    place[i] = 0;
    for (std::size_t j = 0; j < atoms.size(); ++j) {
      for (const auto& link : whole[atoms[j]].links) {
        if (place[link.to] != kNone) continue;
        place[link.to] = atoms.size();
        atoms.push_back(link.to);
      }
    }
    Graph part;
    for (const std::size_t atom : atoms) {
      part.push_back(whole[atom]);
      for (auto& link : part.back().links) link.to = place[link.to];
    }
    parts.push_back(hashOfPart(std::move(part)));
  }
  return combine(std::move(parts));
}

}  // namespace silpack::nci
