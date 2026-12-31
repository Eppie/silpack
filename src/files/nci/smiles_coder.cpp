#include "files/nci/smiles_coder.h"

#include <algorithm>
#include <cstdlib>
#include <tuple>
#include <utility>

#include "core/hash.h"

namespace silpack::nci {
namespace {

std::uint64_t u(int value) { return static_cast<std::uint64_t>(value); }
std::size_t z(int value) { return static_cast<std::size_t>(value); }

/// The electric charge that a charge code in the atom list stands for.
int chargeOf(int code) { return code == 0 || code == 4 ? 0 : 4 - code; }

std::string atomName(const Atom& atom, int hydrogens) {
  constexpr std::array<std::string_view, 10> kCommon = {"B", "C", "N", "O", "F", "P", "S", "Cl", "Br", "I"};
  const std::string element(elementName(atom.element));
  const bool isCommon = std::ranges::find(kCommon, element) != kCommon.end();
  if (isCommon && atom.charge == 0 && atom.parity == 0) return element;

  std::string name = '[' + element;
  if (hydrogens > 0) name += 'H';
  if (hydrogens > 1) name += std::to_string(hydrogens);
  const int charge = chargeOf(atom.charge);
  const char sign = charge > 0 ? '+' : '-';
  if (charge != 0) name += sign;
  if (std::abs(charge) == 2) name += sign;
  if (std::abs(charge) == 3) name += '3';
  return name + ']';
}

// SMILES as a list of atoms.
struct WrittenAtom {
  std::string_view name;
  int parent = -1;             // the atom it follows, by position in the list
  int order = 1;               // of the bond between them
  std::vector<int> ringBonds;  // earlier atoms it closes a ring with
};

/// Returns nothing if there is anything unusual.
std::optional<std::vector<WrittenAtom>> parse(std::string_view smiles) {
  std::vector<WrittenAtom> atoms;
  std::vector<int> branches;
  std::vector<int> openRings(100, -1);
  int last = -1;
  int order = 1;
  for (std::size_t i = 0; i < smiles.size();) {
    const char c = smiles[i];
    std::size_t length = 1;
    if (c == '(') {
      branches.push_back(last);
    } else if (c == ')') {
      if (branches.empty()) return std::nullopt;
      last = branches.back();
      branches.pop_back();
    } else if (c == '=' || c == '#') {
      order = c == '=' ? 2 : 3;
    } else if (c == '.') {
      last = -1;
    } else if ((c >= '0' && c <= '9') || c == '%') {
      if (c == '%') length = 3;
      if (i + length > smiles.size() || last < 0) return std::nullopt;
      int number = 0;
      for (const char digit : smiles.substr(i + length / 3, length - length / 3))
        number = number * 10 + (digit - '0');
      if (number < 0 || number > 99) return std::nullopt;
      int& opened = openRings[z(number)];
      if (opened >= 0) atoms[z(last)].ringBonds.push_back(opened);
      opened = opened >= 0 ? -1 : last;
    } else {
      if (c == '[') {
        length = smiles.substr(i).find(']');
        if (length == std::string_view::npos) return std::nullopt;
        ++length;
      } else if (smiles.substr(i, 2) == "Cl" || smiles.substr(i, 2) == "Br") {
        length = 2;
      }
      atoms.push_back({smiles.substr(i, length), last, order, {}});
      last = static_cast<int>(atoms.size()) - 1;
      order = 1;
    }
    i += length;
  }
  return atoms;
}

}  // namespace

bool SmilesCoder::code(const HeavyAtomGraph& heavyGraph, const std::vector<int>& hydrogens,
                       std::string& smiles) {
  const int size = heavyGraph.size();
  names_.clear();
  looks_.assign(z(size), {});
  for (int i = 0; i < size; ++i) {
    const Atom& atom = heavyGraph.atom(i);
    names_.push_back(atomName(atom, hydrogens[z(i)]));
    looks_[z(i)][0] = hashOf(
        {u(atom.element), u(atom.charge), u(atom.parity), u(hydrogens[z(i)]), u(heavyGraph.degree(i))});
  }
  for (std::size_t distance = 1; distance < kDistances; ++distance) {
    // The last one looks much further, to tell apart all atoms that are different.
    const int rounds = distance + 1 < kDistances ? 1 : 12;
    std::vector<std::uint64_t> now(z(size));
    for (int i = 0; i < size; ++i) now[z(i)] = looks_[z(i)][distance - 1];
    for (int round = 0; round < rounds; ++round) {
      const std::vector<std::uint64_t> before = now;
      for (int i = 0; i < size; ++i) {
        std::uint64_t sum = 0;
        for (const auto& neighbor : heavyGraph.neighbors(i))
          sum += hashOf({before[z(neighbor.atom)], u(neighbor.order)});
        now[z(i)] = hashOf({before[z(i)], sum});
      }
    }
    for (int i = 0; i < size; ++i) looks_[z(i)][distance] = now[z(i)];
  }

  std::vector<int> walk;
  if (const auto found = findWalk(heavyGraph, smiles)) walk = *found;
  if (!coder_.code(isWalk_, !walk.empty(), {0})) return false;

  // Take the walk, and code each decision on the way.
  std::vector<int> taken;
  std::vector<int> path;  // from the start to where the walk is
  std::vector<bool> visited(z(size));
  while (static_cast<int>(taken.size()) < size) {
    const int from = path.empty() ? -1 : path.back();
    const std::vector<Option> choice = options(heavyGraph, from, visited);
    if (choice.empty()) {
      path.pop_back();
      continue;
    }
    const int next = taken.size() < walk.size() ? walk[taken.size()] : -1;
    const int cameFrom = path.size() < 2 ? -1 : path[path.size() - 2];
    const int atom = from < 0 ? codeStart(choice, next) : codeTurn(heavyGraph, choice, from, cameFrom, next);
    visited[z(atom)] = true;
    taken.push_back(atom);
    path.push_back(atom);
  }
  smiles = write(heavyGraph, taken);
  return true;
}

std::vector<SmilesCoder::Option> SmilesCoder::options(const HeavyAtomGraph& heavyGraph, int from,
                                                      const std::vector<bool>& visited) const {
  std::vector<Option> result;
  if (from < 0) {
    for (int i = 0; i < heavyGraph.size(); ++i) {
      if (!visited[z(i)]) result.push_back({.atom = i, .looks = looks_[z(i)].back()});
    }
  } else {
    for (const auto& neighbor : heavyGraph.neighbors(from)) {
      if (!visited[z(neighbor.atom)]) {
        result.push_back(
            {.atom = neighbor.atom, .order = neighbor.order, .looks = looks_[z(neighbor.atom)].back()});
      }
    }
    if (result.size() < 2) return result;
    for (Option& option : result) {
      std::vector<bool> reached = visited;
      std::vector<int> frontier = {option.atom};
      reached[z(option.atom)] = true;
      for (int steps = 1; !frontier.empty(); ++steps) {
        std::vector<int> next;
        for (const int atom : frontier) {
          ++option.reach;
          for (const auto& neighbor : heavyGraph.neighbors(atom)) {
            const int n = neighbor.atom;
            if (visited[z(n)] && (n != from || atom != option.atom) && option.ringSteps == 0)
              option.ringSteps = steps;
            if (reached[z(n)]) continue;
            reached[z(n)] = true;
            next.push_back(n);
          }
        }
        frontier = std::move(next);
      }
    }
  }
  std::ranges::sort(result, [](const Option& a, const Option& b) {
    return std::tie(a.reach, a.order, a.ringSteps, a.looks, a.atom) <
           std::tie(b.reach, b.order, b.ringSteps, b.looks, b.atom);
  });
  return result;
}

int SmilesCoder::codeStart(const std::vector<Option>& options, int next) {
  // Summarize what there is to choose from.
  std::uint64_t all = 0;
  for (const Option& option : options) all += hashOf({looks_[z(option.atom)][0]});

  int same = 0;  // how many atoms that look the same were turned down
  for (std::size_t i = 0; i + 1 < options.size(); ++i) {
    const auto& looks = looks_[z(options[i].atom)];
    same = i > 0 && options[i].looks == options[i - 1].looks ? same + 1 : 0;
    const std::uint64_t repeat = u(std::min(same, 1));
    if (coder_.code(start_, options[i].atom == next,
                    {hashOf({looks[0], repeat}), hashOf({looks[1], repeat}), hashOf({looks[2], repeat}),
                     hashOf({looks[3], repeat}), hashOf({looks[0], all, repeat}),
                     hashOf({looks[0], std::min<std::size_t>(options.size(), 40), repeat})})) {
      return options[i].atom;
    }
  }
  return options.back().atom;
}

int SmilesCoder::codeTurn(const HeavyAtomGraph& heavyGraph, const std::vector<Option>& options, int from,
                          int cameFrom, int next) {
  const auto kind = [](const Option& o) { return hashOf({u(o.order), o.ringSteps > 0}); };
  const std::uint64_t here =
      hashOf({u(heavyGraph.atom(from).element), u(heavyGraph.degree(from)), u(heavyGraph.bondSum(from))});
  for (std::size_t i = 0; i + 1 < options.size(); ++i) {
    // Compare it with the next one, and only roughly with those after that.
    const Option& a = options[i];
    const Option& b = options[i + 1];
    const auto& looksA = looks_[z(a.atom)];
    const auto& looksB = looks_[z(b.atom)];
    const bool sameRing = a.reach == b.reach && a.ringSteps > 0 && b.ringSteps > 0;
    const std::uint64_t base =
        hashOf({i, options.size(), kind(a), kind(b), a.reach == b.reach, a.looks == b.looks});
    if (coder_.code(
            turn_, a.atom == next,
            {base, hashOf({base, u(std::min(a.reach, 12)), u(std::min(b.reach, 20))}),
             hashOf({base, looksA[0], looksB[0]}), hashOf({base, looksA[1], looksB[1]}),
             hashOf({looksA[2], looksB[2], i}), hashOf({base, u(a.ringSteps), u(b.ringSteps), sameRing}),
             hashOf({base, here, cameFrom < 0, u(heavyGraph.atom(a.atom).element),
                     u(heavyGraph.atom(b.atom).element)}),
             hashOf({looksA[3], looksB[3], cameFrom < 0 ? 0 : looks_[z(cameFrom)][0]})})) {
      return a.atom;
    }
  }
  return options.back().atom;
}

std::optional<std::vector<int>> SmilesCoder::findWalk(const HeavyAtomGraph& heavyGraph,
                                                      std::string_view smiles) const {
  const auto written = parse(smiles);
  if (!written || static_cast<int>(written->size()) != heavyGraph.size()) return std::nullopt;

  // Try to find an atom of the molecule for each one in the text, in order. On a dead end, go
  // back to the last one that has another option.
  constexpr int kMaxSteps = 20000;
  struct Attempt {
    std::vector<Option> options;
    std::size_t next = 0;
  };
  std::vector<Attempt> attempts;
  std::vector<int> walk;
  std::vector<bool> visited(z(heavyGraph.size()));
  const auto fits = [&](const WrittenAtom& atom, int candidate) {
    if (names_[z(candidate)] != atom.name) return false;
    std::size_t bonds = 0;
    for (const auto& neighbor : heavyGraph.neighbors(candidate)) {
      if (!visited[z(neighbor.atom)]) continue;
      ++bonds;
      if (atom.parent >= 0 && neighbor.atom == walk[z(atom.parent)]) {
        if (neighbor.order != atom.order) return false;
        continue;
      }
      if (std::ranges::none_of(atom.ringBonds, [&](int i) { return walk[z(i)] == neighbor.atom; }))
        return false;
    }
    return bonds == atom.ringBonds.size() + (atom.parent >= 0);
  };

  for (int step = 0; step < kMaxSteps; ++step) {
    if (walk.size() == written->size()) {
      return write(heavyGraph, walk) == smiles ? std::optional(walk) : std::nullopt;
    }
    const WrittenAtom& atom = (*written)[walk.size()];
    if (attempts.size() == walk.size()) {
      attempts.push_back({options(heavyGraph, atom.parent < 0 ? -1 : walk[z(atom.parent)], visited)});
    }
    Attempt& attempt = attempts.back();
    while (attempt.next < attempt.options.size() && !fits(atom, attempt.options[attempt.next].atom))
      ++attempt.next;
    if (attempt.next < attempt.options.size()) {
      const int chosen = attempt.options[attempt.next++].atom;
      visited[z(chosen)] = true;
      walk.push_back(chosen);
    } else {
      attempts.pop_back();
      if (walk.empty()) return std::nullopt;
      visited[z(walk.back())] = false;
      walk.pop_back();
    }
  }
  return std::nullopt;
}

std::string SmilesCoder::write(const HeavyAtomGraph& heavyGraph, const std::vector<int>& walk) const {
  const int size = static_cast<int>(walk.size());
  std::vector<int> positionOf(z(size));
  for (int i = 0; i < size; ++i) positionOf[z(walk[z(i)])] = i;

  // Every atom follows the last one before it that it has a bond with. Its other bonds to
  // earlier atoms close rings.
  std::vector<int> parent(z(size), -1);
  std::vector<int> order(z(size), 1);
  std::vector<int> lastChild(z(size), -1);
  std::vector<std::pair<int, int>> ringBonds;
  for (int i = 0; i < size; ++i) {
    for (const auto& neighbor : heavyGraph.neighbors(walk[z(i)])) {
      const int j = positionOf[z(neighbor.atom)];
      if (j < i && j > parent[z(i)]) {
        parent[z(i)] = j;
        order[z(i)] = neighbor.order;
      }
    }
    if (parent[z(i)] >= 0) lastChild[z(parent[z(i)])] = i;
    for (const auto& neighbor : heavyGraph.neighbors(walk[z(i)])) {
      const int j = positionOf[z(neighbor.atom)];
      if (j < i && j != parent[z(i)]) ringBonds.emplace_back(j, i);
    }
  }
  std::ranges::sort(ringBonds);

  std::string text;
  std::vector<int> openBranches;  // the first atom of each
  for (int i = 0; i < size; ++i) {
    const int before = parent[z(i)];
    if (before < 0 && i > 0) text += '.';
    // Close all branches that ended before this atom.
    while (!openBranches.empty() && parent[z(openBranches.back())] >= before) {
      if (before >= 0) text += ')';
      openBranches.pop_back();
    }
    if (before >= 0 && lastChild[z(before)] != i) {
      text += '(';
      openBranches.push_back(i);
    }
    if (order[z(i)] > 1) text += order[z(i)] == 2 ? '=' : '#';
    text += names_[z(walk[z(i)])];
    for (std::size_t r = 0; r < ringBonds.size(); ++r) {
      if (ringBonds[r].first != i && ringBonds[r].second != i) continue;
      if (r + 1 >= 10) text += '%';
      text += std::to_string(r + 1);
    }
  }
  return text;
}

}  // namespace silpack::nci
