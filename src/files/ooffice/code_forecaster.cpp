#include "files/ooffice/code_forecaster.h"

#include <initializer_list>

#include "core/hash.h"

namespace silpack::ooffice {

using namespace x86;
using std::uint64_t;

CodeForecaster::CodeForecaster(const X86InstructionState& state) : state_(state) {}

CodeForecaster::Field& CodeForecaster::field(const FieldModel& model) {
  const auto [field, isNew] = fields_.try_emplace(&model);
  if (isNew) {
    field->second.number = fields_.size() - 1;
    if (model.usesForecast()) field->second.output = network_.addOutputHead(std::size_t{1} << model.bits());
  }
  return field->second;
}

std::span<const float> CodeForecaster::forecast(const FieldModel& model) {
  const Field& next = field(model);
  if (!model.usesForecast()) return {};
  tokens_.push_back(static_cast<std::uint32_t>(kMostFields * kValues + next.number));
  addFacts();
  network_.advance(tokens_);
  tokens_.clear();
  return network_.forecast(next.output);
}

void CodeForecaster::learn(const FieldModel& model, std::uint32_t value) {
  if (model.usesForecast()) network_.learn(value);
  tokens_.push_back(static_cast<std::uint32_t>(field(model).number * kValues + value));
}

void CodeForecaster::addFacts() {
  const Machine& m = state_.machine;
  const CodeInstruction &x = state_.current, &a = state_.last(1), &b = state_.last(2), &c = state_.last(3);
  const auto rank = [&](Register r) -> uint64_t { return m.rank(r); };
  const auto number = [](auto n) { return static_cast<uint64_t>(n); };
  const std::initializer_list<uint64_t> facts = {
      x.opcode == 0 ? 0 : hashOf({x.opcode, number(x.modRm)}),
      m.unreadWrites(),
      m.unreadWritesByRank(),
      hashOf({number(m.pushes()), atMost(state_.sinceCall, 8)}),
      hashOf({number(m.nextToRestore()), m.depth() == 0, number(m.depth()) - number(m.frameDepth())}),
      hashOf({atMost(state_.labels.distance(x.position), 16), state_.isAfterFlowEnd,
              number(state_.labelReferences)}),
      state_.lastCalls[0],
      a.form,
      b.form,
      a.canonical,
      b.canonical,
      c.canonical,
      m.identity(kEax),
      m.identity(kEcx),
      m.identity(kEdx),
      m.identity(kEsi),
      m.identity(kEdi),
      m.flags(),
      number(m.lastWritten()),
      m.argument(0),
      atMost(m.instructions(), 40),
      a.full,
      hashOf({rank(kEax), rank(kEcx), rank(kEdx)}),
      hashOf({rank(kEsi), rank(kEdi), rank(kEbx), rank(kEbp)}),
      number(state_.variables.last(1)),
      state_.base(),
      state_.lastDisplacement(state_.base()),
      state_.functionStart >> 12,
      state_.labels.branch(),
      state_.labels.distance(x.position) == 1,
      hashOf({state_.labels.distance(x.position) == 1, a.form}),
      hashOf({state_.labels.distance(x.position) == 1, m.unreadWrites()}),
  };
  std::uint32_t start = kMostFields * (kValues + 1);
  for (const uint64_t fact : facts) {
    tokens_.push_back(start + static_cast<std::uint32_t>(hashOf({fact, start}) % kFactValues));
    start += kFactValues;
  }
}

}  // namespace silpack::ooffice
