#include "files/xray/phase_forecast.h"

#include <algorithm>
#include <utility>

#include "core/model/stretch_squash.h"

namespace silpack::xray {
namespace {

constexpr float kStartMoves = 30.0f;  // spread evenly
constexpr float kTrust = 0.7f;        // in each lag, because they partly know the same
constexpr std::size_t kBlur = 50;     // one in this many phases

/// Averages each value with those up to `reach` before and after it.
std::vector<float> circularMovingAverage(const std::vector<float>& values, std::size_t reach) {
  const std::size_t size = values.size();
  std::vector<float> result(size);
  for (std::size_t i = 0; i < size; ++i) {
    for (std::size_t j = 0; j <= 2 * reach; ++j) result[i] += values[(i + size + j - reach) % size];
    result[i] /= static_cast<float>(2 * reach + 1);
  }
  return result;
}

}  // namespace

PhaseForecast::PhaseForecast(std::size_t phases)
    : lags_{Lag{1, std::vector<float>(phases, kStartMoves / static_cast<float>(phases))},
            // Then it is the turn of the same mirror.
            Lag{4, std::vector<float>(phases, kStartMoves / static_cast<float>(phases))}},
      next_(phases) {}

void PhaseForecast::add(std::vector<float> row) {
  const std::size_t phases = row.size();
  rows_.push_back(std::move(row));
  std::fill(next_.begin(), next_.end(), 0.0f);
  for (Lag& lag : lags_) {
    if (rows_.size() <= lag.rows) continue;
    learnPhaseShifts(lag);

    float total = 0.0f;
    for (const float count : lag.moves) total += count;
    const std::vector<float>& from = rows_[rows_.size() - lag.rows];
    std::vector<float> likely(phases);
    for (std::size_t phase = 0; phase < phases; ++phase) {
      for (std::size_t move = 0; move < phases; ++move) {
        likely[(phase + move) % phases] += from[phase] * lag.moves[move];
      }
    }
    for (std::size_t phase = 0; phase < phases; ++phase) {
      next_[phase] += kTrust * naturalLog(likely[phase] / total * static_cast<float>(phases) + 1e-3f);
    }
  }
}

void PhaseForecast::learnPhaseShifts(Lag& lag) const {
  const std::vector<float>& from = rows_[rows_.size() - 1 - lag.rows];
  const std::vector<float>& to = rows_.back();
  const std::size_t phases = to.size();
  std::vector<float> moves(phases);
  for (std::size_t phase = 0; phase < phases; ++phase) {
    for (std::size_t move = 0; move < phases; ++move)
      moves[move] += from[phase] * to[(phase + move) % phases];
  }
  const std::size_t reach = (phases + kBlur / 2) / kBlur;
  moves = circularMovingAverage(circularMovingAverage(moves, reach), reach);
  for (std::size_t move = 0; move < phases; ++move) lag.moves[move] += moves[move];
}

}  // namespace silpack::xray
