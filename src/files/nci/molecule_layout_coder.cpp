#include "files/nci/molecule_layout_coder.h"

#include <algorithm>
#include <bit>
#include <cmath>
#include <optional>
#include <stdexcept>

#include "core/hash.h"

namespace silpack::nci {
namespace {

constexpr double kUnit = 10000;  // positions are in units of 0.0001
constexpr double kSameShape = 5;
constexpr double kStraight = 5;
constexpr int kMaxUses = 1000;
constexpr int kLeftMargin = 20000;
constexpr std::size_t kMaxShapes = 4096;

std::uint64_t u(int value) { return static_cast<std::uint64_t>(value); }
std::size_t z(int value) { return static_cast<std::size_t>(value); }

Point operator+(Point a, Point b) { return {a.x + b.x, a.y + b.y}; }
Point operator-(Point a, Point b) { return {a.x - b.x, a.y - b.y}; }
Point operator*(Point a, double b) { return {a.x * b, a.y * b}; }
double dot(Point a, Point b) { return a.x * b.x + a.y * b.y; }
/// Positive if `b` is to the left of `a`.
double cross(Point a, Point b) { return a.x * b.y - a.y * b.x; }
Point left(Point a) { return {-a.y, a.x}; }
double length(Point a) { return std::sqrt(dot(a, a)); }
Point unit(Point a) {
  const double size = length(a);
  return size > 0 ? a * (1 / size) : Point{1, 0};
}
int roundToInt(double x) { return static_cast<int>(std::floor(x + 0.5)); }
int sideOf(double across) { return across > 0.1 * kUnit ? 1 : across < -0.1 * kUnit ? -1 : 0; }

Point positionOf(const Atom& atom) { return {static_cast<double>(atom.x), static_cast<double>(atom.y)}; }

/// Where an atom with the given neighbors has most room for another one.
Point freeDirection(Point atom, const std::vector<Point>& neighbors) {
  if (neighbors.empty()) return {1, 0};
  Point sum;
  for (const Point& neighbor : neighbors) sum = sum + unit(atom - neighbor);
  if (length(sum) > 0.1) return unit(sum);
  return left(unit(atom - neighbors[0]));  // they are on opposite sides
}

int howClose(Point place, const std::vector<Point>& others) {
  double closest = 9;
  for (const Point& other : others) {
    const Point d = (place - other) * (1 / kUnit);
    closest = std::min(closest, dot(d, d));
  }
  constexpr std::array kLimits = {0.1, 0.5, 0.9, 1.2, 2.5, 3.2, 4.2};
  return static_cast<int>(std::ranges::count_if(kLimits, [&](double limit) { return closest > limit; }));
}

/// The smallest ring that has a bond between the two atoms, starting with `from` and
/// ending with `to`. Empty if there is none.
std::vector<int> smallestRing(const HeavyAtomGraph& heavyGraph, int from, int to,
                              const std::vector<bool>& preferred) {
  constexpr int kMaxSize = 20;
  std::vector<int> cameFrom(z(heavyGraph.size()), -1);
  std::vector<int> frontier = {from};
  cameFrom[z(from)] = from;
  for (int size = 2; size <= kMaxSize && !frontier.empty(); ++size) {
    std::vector<int> next;
    for (const bool wanted : {true, false}) {
      for (const int atom : frontier) {
        for (const auto& neighbor : heavyGraph.neighbors(atom)) {
          const int n = neighbor.atom;
          if (cameFrom[z(n)] >= 0 || (atom == from && n == to) || preferred[z(n)] != wanted) continue;
          cameFrom[z(n)] = atom;
          next.push_back(n);
        }
      }
    }
    if (cameFrom[z(to)] >= 0) {
      std::vector<int> ring = {to};
      while (ring.back() != from) ring.push_back(cameFrom[z(ring.back())]);
      std::ranges::reverse(ring);
      return ring;
    }
    frontier = std::move(next);
  }
  return {};
}

}  // namespace

void MoleculeLayoutCoder::code(const HeavyAtomGraph& heavyGraph, Molecule& molecule) {
  localLines_.clear();
  places_.assign(molecule.atoms.size(), {});
  placed_.assign(molecule.atoms.size(), false);
  placementOf_.assign(molecule.atoms.size(), -1);
  codeHeavyAtoms(heavyGraph, molecule);
  codeHydrogens(heavyGraph, molecule);
}

MoleculeLayoutCoder::Clues MoleculeLayoutCoder::cluesFor(const HeavyAtomGraph& heavyGraph,
                                                         const std::vector<Placement>& placements, int atom,
                                                         int parent) const {
  const Point center = places_[z(parent)];
  std::vector<int> around;  // the parent's bonds that are in place
  for (const auto& neighbor : heavyGraph.neighbors(parent)) {
    if (placed_[z(neighbor.atom)]) around.push_back(neighbor.atom);
  }
  int order = 1;
  int highestOrder = 1;
  for (const auto& neighbor : heavyGraph.neighbors(parent)) {
    if (neighbor.atom == atom) order = neighbor.order;
    highestOrder = std::max(highestOrder, neighbor.order);
  }
  int opening = 0;  // the angle between the first two
  if (around.size() >= 2) {
    opening =
        roundToInt(50 * dot(unit(places_[z(around[0])] - center), unit(places_[z(around[1])] - center))) +
        100;
  }

  // The part of the ring that is in place shows its size and on which side it is.
  const std::vector<int> ring = smallestRing(heavyGraph, parent, atom, placed_);
  std::size_t run = 0;
  while (run + 1 < ring.size() && placed_[z(ring[run + 1])]) ++run;
  int ringTurn = 0;
  int ringSide = 0;
  if (run >= 1) {
    const Point back = places_[z(ring[1])] - center;
    ringTurn = roundToInt(length(back) / kUnit * 100);
    std::vector<Point> neighbors;
    for (const int n : around) neighbors.push_back(places_[z(n)]);
    const Point direction = freeDirection(center, neighbors);
    if (run >= 2) {
      const Point before = places_[z(ring[2])] - places_[z(ring[1])];
      ringTurn = ringTurn * 256 + roundToInt(50 * dot(unit(back), unit(before))) + 100;
      ringSide = sideOf(cross(unit(back), before)) * -1 + 2;
      if (around.size() >= 2) ringSide = sideOf(cross(direction, back)) + 6;
    } else {
      ringSide = sideOf(cross(direction, back)) + 10;
    }
  }

  // The bonds of the atom before the parent: chains zigzag.
  int beforeSides = 0;
  int beforeRing = 0;
  if (around.size() == 1) {
    const int before = around[0];
    const Point incoming = unit(center - places_[z(before)]);
    for (const auto& neighbor : heavyGraph.neighbors(before)) {
      if (neighbor.atom == parent || !placed_[z(neighbor.atom)]) continue;
      const int side = sideOf(cross(incoming, places_[z(neighbor.atom)] - places_[z(before)]));
      beforeSides |= side > 0 ? 1 : side < 0 ? 2 : 4;
    }
    beforeRing = static_cast<int>(smallestRing(heavyGraph, before, parent, placed_).size());
  }

  const Placement& up = placements[z(placementOf_[z(parent)])];
  const Placement& last = placements.back();
  const std::uint64_t base =
      hashOf({around.size(), u(heavyGraph.degree(parent)), ring.size(), u(opening), u(order), u(beforeRing)});
  const std::uint64_t kinds = hashOf({u(heavyGraph.atom(parent).element), u(heavyGraph.atom(atom).element)});
  Clues clues;
  clues.id = {base,
              hashOf({base, std::min<std::size_t>(run, 3), u(ringTurn)}),
              hashOf({base, u(up.shape), u(ringTurn)}),
              hashOf({base, kinds, u(highestOrder), u(heavyGraph.degree(atom))}),
              hashOf({base, u(last.shape), u(up.shape), u(last.atom == parent)}),
              hashOf({around.size(), ring.size(), u(ringTurn), u(opening)}),
              hashOf({base, u(up.shape), u(up.side), u(ringSide), u(beforeSides), kinds})};
  clues.side = {hashOf({u(ringSide), u(beforeSides), around.size()}),
                hashOf({u(ringSide), u(beforeSides), base}),
                hashOf({u(ringSide), u(beforeSides), u(up.side), u(up.shape), u(last.side)}),
                hashOf({u(ringSide), u(up.side), base, u(last.side), u(last.atom == parent)}),
                hashOf({u(ringSide), u(beforeSides), around.size()}),
                hashOf({u(ringSide), u(beforeSides), kinds, u(up.side), u(heavyGraph.degree(atom))})};
  return clues;
}

Point MoleculeLayoutCoder::codeShape(ShapeSet& set, Placement& placement, Clues& clues, Point direction,
                                     Point actual, Point actualDirection, const std::vector<Point>& others) {
  // The compressor looks for the shape that fits.
  const double actualAlong = dot(actual, actualDirection);
  const double actualAcross = cross(actualDirection, actual);
  int id = 0;
  double best = kSameShape * kSameShape;
  for (std::size_t i = 1; i < set.shapes.size(); ++i) {
    const double a = set.shapes[i].along - actualAlong;
    const double b = set.shapes[i].across - std::abs(actualAcross);
    if (a * a + b * b < best) {
      best = a * a + b * b;
      id = static_cast<int>(i);
    }
  }

  const auto field = [&]<std::size_t N>(ContextMixingSymbolModel& model, unsigned which, int value,
                                        std::uint64_t high,
                                        const std::array<std::uint64_t, N>& cluesForField) {
    const std::array<std::uint32_t, 7> tokens = {set.previous,
                                                 192 + which,
                                                 200 + static_cast<std::uint32_t>(high),
                                                 300 + static_cast<std::uint32_t>(cluesForField[0] & 1023),
                                                 1400 + static_cast<std::uint32_t>(cluesForField[1] & 2047),
                                                 3500 + static_cast<std::uint32_t>(cluesForField[2] & 2047),
                                                 5600 + static_cast<std::uint32_t>(cluesForField[4] & 2047)};
    set.sequence.advance(tokens);
    const std::array forecasts = {set.sequence.forecast(set.outputs[which])};
    const std::array<std::size_t, 2> mixerContexts = {cluesForField[0] & 31, high & 15};
    std::array<std::optional<std::uint64_t>, N> contexts;
    for (std::size_t i = 0; i < contexts.size(); ++i) contexts[i] = hashOf({cluesForField[i], high});
    model.begin(contexts, {}, mixerContexts, forecasts);
    const auto result = coder_.codeWith(model, static_cast<std::uint32_t>(value));
    set.previous = 64 * which + result;
    set.sequence.learn(result);
    return static_cast<int>(result);
  };
  const int high = field(set.idHigh, 0, id >> 6, 0, clues.id);
  id = high << 6 | field(set.idLow, 1, id & 63, u(high) + 1, clues.id);

  if (z(id) >= set.shapes.size()) throw std::runtime_error("invalid NCI shape reference");
  Shape shape = set.shapes[z(id)];
  if (id == 0) {
    shape.along = static_cast<double>(set.along.code(coder_, roundToInt(actualAlong), clues.id[0]));
    shape.across =
        static_cast<double>(set.across.code(coder_, roundToInt(std::abs(actualAcross)), clues.id[0]));
    if (set.shapes.size() < kMaxShapes) {
      id = static_cast<int>(set.shapes.size());
      set.shapes.push_back(shape);
    }
  }
  placement.shape = id;
  placement.side = 0;
  if (shape.across > kStraight) {
    const Point center = places_[z(placement.parent)];
    const Point ahead = center + direction * shape.along;
    const Point aside = left(direction) * shape.across;
    const int crowding = howClose(ahead + aside, others) * 8 + howClose(ahead - aside, others);
    auto& c = clues.side;
    c[4] = hashOf({c[4], u(crowding)});
    c[1] = hashOf({c[1], u(crowding), u(id)});
    const bool isLeft = field(set.side, 2, actualAcross > 0, u(id & 63), c);
    placement.side = isLeft ? 1 : -1;
  }
  // Most bond lengths are either one unit or 0.62 units and angles are
  // multiples of 15 degrees. Replacing the rounded template by its exact
  // projections avoids accumulating rounding error along the chain.
  const double radius = (&set == &heavy_ ? 1.0 : 0.62) * kUnit;
  const double half = radius * 0.5;
  const double diagonal = half * std::sqrt(2.0);
  const double sine60 = half * std::sqrt(3.0);
  const double sine15 = (sine60 - half) / std::sqrt(2.0);
  const double sine75 = (sine60 + half) / std::sqrt(2.0);
  const auto snap = [&](double value) {
    for (double v : {0.0, sine15, half, diagonal, sine60, sine75, radius}) {
      if (std::abs(std::abs(value) - v) < 2.0) return value < 0 ? -v : v;
    }
    return value;
  };
  return direction * snap(shape.along) + left(direction) * (snap(shape.across) * placement.side);
}

void MoleculeLayoutCoder::learn(ShapeSet& set, const Placement& placement, Point actual,
                                Point actualDirection) {
  if (placement.shape == 0) return;
  Shape& shape = set.shapes[z(placement.shape)];
  const double along = dot(actual, actualDirection);
  const double across = cross(actualDirection, actual) * (placement.side == 0 ? 1 : placement.side);
  if (std::abs(along - shape.along) > kSameShape || std::abs(across - shape.across) > kSameShape) return;
  if (shape.uses < kMaxUses) ++shape.uses;
  shape.along += (along - shape.along) / shape.uses;
  shape.across += (across - shape.across) / shape.uses;
}

int MoleculeLayoutCoder::codeError(ShapeSet& set, double predicted, int actual, int uses, int& lastError,
                                   double aligned) {
  constexpr int kCenter = 7;
  constexpr int kLarge = 15;
  const int rounded = roundToInt(predicted);
  const int fraction = static_cast<int>((predicted - rounded + 0.5) * 16);
  const int trust = uses < 2 ? uses : uses < 5 ? 2 : uses < 30 ? 3 : 4;
  // Repeated drawings have many atoms on exactly the same lines. Check the
  // nearby grid lines to decide which way the new coordinate is likely to round.
  int nearest = 0;
  unsigned peak = 0;
  unsigned total = 0;
  for (int delta = -3; delta <= 3; ++delta) {
    const auto it = set.coordinates.find(std::abs(rounded + delta));
    if (it == set.coordinates.end()) continue;
    total += it->second;
    if (it->second > peak) {
      peak = it->second;
      nearest = delta;
    }
  }
  const auto line = u(nearest + 3) * 16 + u(std::bit_width(peak));
  const auto share = total ? peak * 8 / total : 0;
  const int units = roundToInt(predicted * 100) - rounded * 100;
  // A whole drawing shares the same fractional offset. In particular, atoms above
  // and below the axis often use the same absolute coordinates.
  const int sign = rounded < 0 ? -1 : 1;
  const int key = std::abs(rounded);
  const auto prior = localLines_.find(key);
  const auto nearby = prior == localLines_.end() ? 0 : u(std::clamp(sign * prior->second, -3, 3) + 4);
  const int cell = roundToInt((predicted - 5000 * roundToInt(predicted / 5000)) * 100);
  const auto position = hashOf({u(cell), u(trust)});
  int error = actual - rounded;
  const int symbol = std::abs(error) <= kCenter ? error + kCenter : kLarge;
  const auto shift = u(std::clamp(roundToInt(aligned) - rounded, -3, 3) + 3);
  const auto distance = u(std::clamp(roundToInt((aligned - rounded) * 32), -63, 63) + 63);
  const std::array<std::optional<std::uint64_t>, 22> contexts = {
      hashOf({u(trust), u(lastError)}),
      hashOf({u(trust), u(fraction)}),
      hashOf({u(trust), u(fraction), u(lastError)}),
      u(fraction),
      hashOf({line, share}),
      hashOf({u(fraction), line, share}),
      hashOf({u(rounded), u(trust)}),
      hashOf({u(units), u(trust)}),
      hashOf({u(rounded), u(units)}),
      hashOf({u(rounded), u(fraction)}),
      hashOf({nearby, u(fraction), u(trust)}),
      hashOf({nearby, line, u(fraction)}),
      hashOf({u(key), u(units * sign), u(sign)}),
      hashOf({nearby, u(lastError)}),
      position,
      hashOf({position, nearby}),
      hashOf({u(key), nearby, u(sign)}),
      hashOf({shift, u(fraction), u(trust)}),
      hashOf({shift, line, share}),
      hashOf({shift, nearby, u(fraction)}),
      hashOf({distance, u(trust)}),
      hashOf({distance, u(fraction), u(lastError)})};
  const std::array<std::size_t, 3> mixerContexts = {u(trust), u(std::clamp(fraction + 1, 0, 17)),
                                                    u(lastError)};
  const auto token = [](std::uint64_t value) { return static_cast<std::uint32_t>(value); };
  const std::array<std::uint32_t, 14> hints = {set.previousError,
                                               16 + token(u(lastError)),
                                               32u + set.vertical,
                                               40 + token(u(trust)),
                                               64 + token(u(fraction)),
                                               96 + token(nearby),
                                               128 + token(u(units + 50)),
                                               256 + token(line),
                                               512 + token(hashOf({line, share}) & 511),
                                               1024 + token(position & 2047),
                                               3072 + token(hashOf({u(key)}) & 4095),
                                               7168 + set.previous,
                                               7360 + token(shift),
                                               7400 + token(distance)};
  set.rounding.advance(hints);
  const std::array forecasts = {set.rounding.forecast(set.errorOutput)};
  set.error.begin(contexts, {}, mixerContexts, forecasts);
  const int coded = static_cast<int>(coder_.codeWith(set.error, static_cast<std::uint32_t>(symbol)));
  error = coded == kLarge ? static_cast<int>(set.largeError.code(coder_, error)) : coded - kCenter;
  set.rounding.learn(static_cast<std::uint32_t>(coded));
  set.previousError = static_cast<std::uint32_t>(coded);
  set.vertical = !set.vertical;
  lastError = coded;
  localLines_[key] = sign * error;
  ++set.coordinates[std::abs(rounded + error)];
  return rounded + error;
}

void MoleculeLayoutCoder::codeHeavyAtoms(const HeavyAtomGraph& heavyGraph, Molecule& molecule) {
  const auto at = [&](int i) { return positionOf(molecule.atoms[z(i)]); };
  const auto placedNeighbors = [&](int i, auto position) {
    std::vector<Point> result;
    for (const auto& neighbor : heavyGraph.neighbors(i)) {
      if (placed_[z(neighbor.atom)]) result.push_back(position(neighbor.atom));
    }
    return result;
  };
  const auto predictedPlace = [&](int i) { return places_[z(i)]; };

  int edge = kLeftMargin;  // where the next part starts
  int done = 0;
  while (done < heavyGraph.size()) {
    // One connected part at a time. First all shapes, in relation to its first atom.
    std::vector<Placement> placements;
    std::vector<Point> others;
    std::vector<Point> actualDirections;
    for (;;) {
      Placement next;
      next.atom = -1;
      for (int i = 0; i < heavyGraph.size() && next.atom < 0; ++i) {
        if (placed_[z(i)]) continue;
        if (placements.empty()) next.atom = i;
        for (const auto& neighbor : heavyGraph.neighbors(i)) {
          if (!placed_[z(neighbor.atom)]) continue;
          next.atom = i;
          next.parent = std::max(next.parent, neighbor.atom);
        }
      }
      if (next.atom < 0) break;

      const int parent = next.parent;
      Point place;
      Point actualDirection;
      if (parent >= 0) {
        Clues clues = cluesFor(heavyGraph, placements, next.atom, parent);
        const Point direction = freeDirection(places_[z(parent)], placedNeighbors(parent, predictedPlace));
        actualDirection = freeDirection(at(parent), placedNeighbors(parent, at));
        place = places_[z(parent)] + codeShape(heavy_, next, clues, direction, at(next.atom) - at(parent),
                                               actualDirection, others);
      }
      actualDirections.push_back(actualDirection);
      places_[z(next.atom)] = place;
      placed_[z(next.atom)] = true;
      placementOf_[z(next.atom)] = static_cast<int>(placements.size());
      placements.push_back(next);
      others.push_back(place);
      ++done;
    }

    // Then where the whole part goes: at the left edge, and centered around 0.
    Point low = others[0];
    Point high = others[0];
    for (const Point& p : others) {
      low = {std::min(low.x, p.x), std::min(low.y, p.y)};
      high = {std::max(high.x, p.x), std::max(high.y, p.y)};
    }
    const std::uint64_t isFirst = edge == kLeftMargin;
    Point shift = {edge - low.x, -(low.y + high.y) / 2};
    const Point actualFirst = at(placements[0].atom);
    shift.x += static_cast<double>(originX_.code(coder_, roundToInt(actualFirst.x - shift.x), isFirst));
    shift.y += static_cast<double>(originY_.code(coder_, roundToInt(actualFirst.y - shift.y), isFirst));
    edge = roundToInt(high.x + shift.x);

    // Then the errors, which the atoms attached to an atom inherit.
    // Rounding one coordinate restricts the possible translation of the whole
    // drawing. Start a new interval when a shape no longer fits the old one.
    struct Translation {
      double low = -0.5;
      double high = 0.5;
      double center() const { return (low + high) * 0.5; }
      void observe(double offset) {
        low = std::max(low, offset - 0.5);
        high = std::min(high, offset + 0.5);
        if (low > high) {
          low = offset - 0.5;
          high = offset + 0.5;
        }
      }
    } x, y;
    int lastErrorX = 7;
    int lastErrorY = 7;
    for (const Placement& placement : placements) {
      Atom& atom = molecule.atoms[z(placement.atom)];
      Point& place = places_[z(placement.atom)];
      const Point relative =
          placement.parent < 0 ? place : place - others[z(placementOf_[z(placement.parent)])];
      const Point predicted = placement.parent < 0 ? place + shift : places_[z(placement.parent)] + relative;
      const int uses = placement.parent < 0 ? kMaxUses : heavy_.shapes[z(placement.shape)].uses;
      const Point aligned = place + shift;
      atom.x = codeError(heavy_, predicted.x, atom.x, uses, lastErrorX, aligned.x + x.center());
      atom.y = codeError(heavy_, predicted.y, atom.y, uses, lastErrorY, aligned.y + y.center());
      x.observe(atom.x - aligned.x);
      y.observe(atom.y - aligned.y);
      place = {std::clamp(predicted.x, atom.x - 0.5, atom.x + 0.5),
               std::clamp(predicted.y, atom.y - 0.5, atom.y + 0.5)};
    }

    // Now that the real places are known, improve the shapes.
    for (const Placement& placement : placements) placed_[z(placement.atom)] = false;
    for (const Placement& placement : placements) {
      if (placement.parent >= 0) {
        const Point direction = freeDirection(at(placement.parent), placedNeighbors(placement.parent, at));
        learn(heavy_, placement, at(placement.atom) - at(placement.parent), direction);
      }
      placed_[z(placement.atom)] = true;
    }
  }
}

void MoleculeLayoutCoder::codeHydrogens(const HeavyAtomGraph& heavyGraph, Molecule& molecule) {
  const std::size_t hydrogens = molecule.atoms.size() - z(heavyGraph.size());
  std::vector<Point> others(places_.begin(), places_.begin() + heavyGraph.size());
  Placement last;
  Placement beforeLast;
  int lastErrorX = 7;
  int lastErrorY = 7;
  for (std::size_t b = molecule.bonds.size() - hydrogens; b < molecule.bonds.size(); ++b) {
    const Bond& bond = molecule.bonds[b];
    const int parent = bond.from;
    if (parent != last.parent) last = beforeLast = Placement{};
    Atom& atom = molecule.atoms[z(bond.to)];
    const bool isLast = b + 1 == molecule.bonds.size() || molecule.bonds[b + 1].from != parent;

    std::vector<Point> neighbors;
    std::vector<Point> actualNeighbors;
    std::uint64_t orders = 0;
    for (const auto& neighbor : heavyGraph.neighbors(parent)) {
      neighbors.push_back(places_[z(neighbor.atom)]);
      actualNeighbors.push_back(positionOf(molecule.atoms[z(neighbor.atom)]));
      orders = orders * 4 + u(neighbor.order);
    }
    const Point center = places_[z(parent)];
    int opening = 0;
    if (neighbors.size() >= 2) {
      opening = roundToInt(50 * dot(unit(neighbors[0] - center), unit(neighbors[1] - center))) + 100;
    }
    const std::uint64_t element = u(heavyGraph.atom(parent).element);
    const std::uint64_t base = hashOf({neighbors.size(), u(last.shape), u(beforeLast.shape), isLast});
    const std::uint64_t sides = hashOf({u(last.side), u(beforeLast.side), base});
    Clues clues;
    clues.id = {base,
                hashOf({base, u(opening)}),
                hashOf({base, element}),
                hashOf({base, element, u(opening)}),
                hashOf({base, element, orders}),
                hashOf({sides, element, u(opening)}),
                hashOf({sides, element, orders, u(opening)})};
    clues.side = {sides,
                  hashOf({sides, u(opening)}),
                  hashOf({sides, element}),
                  hashOf({sides, element, orders}),
                  sides,
                  hashOf({sides, element, u(opening)})};

    Placement placement;
    placement.atom = bond.to;
    placement.parent = parent;
    const Point actualCenter = positionOf(molecule.atoms[z(parent)]);
    const Point actualDirection = freeDirection(actualCenter, actualNeighbors);
    const Point offset = codeShape(hydrogen_, placement, clues, actualDirection,
                                   positionOf(atom) - actualCenter, actualDirection, others);
    const Point predicted = actualCenter + offset;
    const int uses = hydrogen_.shapes[z(placement.shape)].uses;
    const Point alternative = center + offset;
    atom.x = codeError(hydrogen_, predicted.x, atom.x, uses, lastErrorX, alternative.x);
    atom.y = codeError(hydrogen_, predicted.y, atom.y, uses, lastErrorY, alternative.y);
    learn(hydrogen_, placement, positionOf(atom) - actualCenter, actualDirection);
    beforeLast = last;
    last = placement;
  }
}

}  // namespace silpack::nci
