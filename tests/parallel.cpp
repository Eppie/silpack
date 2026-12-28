#include "suite.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <barrier>
#include <cstddef>
#include <future>
#include <thread>

#include "core/parallel.h"

namespace tests {
namespace {

struct Failure {
  std::size_t index;
};

bool independentParts() {
  const auto caller = std::this_thread::get_id();
  std::array<unsigned, 23> seen{};
  silpack::parallelFor(0, [&](std::size_t) { ++seen[0]; });
  silpack::parallelFor(
      seen.size(),
      [&](std::size_t i) {
        if (caller == std::this_thread::get_id()) ++seen[i];
      },
      1);
  silpack::parallelFor(seen.size(), [&](std::size_t i) { ++seen[i]; }, 3);
  return std::ranges::all_of(seen, [](unsigned n) { return n == 2; });
}

bool reusablePool() {
  silpack::WorkerPool pool(3);
  std::array<unsigned, 9> seen{};
  try {
    pool.run(seen.size(), [&](std::size_t i) {
      ++seen[i];
      if (i == 1 || i == 4) throw Failure{i};
    });
    return false;
  } catch (const Failure& failure) {
    if (failure.index != 1) return false;
  }
  pool.run(seen.size(), [&](std::size_t i) { ++seen[i]; });
  return std::ranges::all_of(seen, [](unsigned n) { return n == 2; });
}

// Every section must be able to reach the first barrier. If one drops out
// between rounds, the others still finish before the exception escapes.
bool cooperatingSections() {
  std::barrier gate(4);
  std::atomic<unsigned> done = 0;
  try {
    silpack::runTogether(4, [&](std::size_t i) {
      gate.arrive_and_wait();
      if (i == 2) {
        gate.arrive_and_drop();
        throw Failure{i};
      }
      gate.arrive_and_wait();
      ++done;
    });
  } catch (const Failure& failure) {
    return failure.index == 2 && done == 3;
  }
  return false;
}

bool failedProducer() {
  // The consumer must be able to use the first item while its producer is
  // still running. A missing second item should report the producer's error.
  std::promise<void> used;
  auto first = used.get_future();
  const auto produce = [&](auto& signals) {
    signals[0].set_value();
    first.get();
    throw Failure{1};
  };
  bool released = false;
  try {
    silpack::pipeline(2, produce, [&](auto& items) {
      items[0].get();
      used.set_value();
      try {
        items[1].get();
      } catch (const std::future_error&) {
        released = true;
        throw;
      }
    });
  } catch (const Failure& failure) {
    return failure.index == 1 && released;
  }
  return false;
}

bool backgroundTask() {
  auto result = silpack::startTask([]() -> int { throw Failure{7}; });
  try {
    result.get();
  } catch (const Failure& failure) {
    return failure.index == 7;
  }
  return false;
}

}  // namespace

void testParallel(Suite& suite) {
  suite.check(independentParts(), "serial and parallel indexed work");
  suite.check(reusablePool(), "worker exception order and reuse");
  suite.check(cooperatingSections(), "barrier after one section fails");
  suite.check(failedProducer(), "pipeline wakes consumer on producer failure");
  suite.check(backgroundTask(), "background task exception");
}

}  // namespace tests
