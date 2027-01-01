#include "suite.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <barrier>
#include <chrono>
#include <cstddef>
#include <future>
#include <thread>
#include <utility>

#include "core/array.h"
#include "core/assistant.h"
#include "core/parallel.h"
#include "core/team.h"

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

bool publishedItems() {
  std::array<unsigned, 64> items{};
  bool exact = true;
  silpack::pipeline(
      items.size(),
      [&](auto& signals) {
        for (std::size_t i = items.size(); i-- > 0;) {
          items[i] = static_cast<unsigned>(i) + 1;
          signals[i].finish();
        }
      },
      [&](auto& ready) {
        for (std::size_t i = 0; i < items.size(); ++i) {
          ready[i].wait();
          exact = exact && items[i] == i + 1;
        }
      });
  return exact;
}

bool shortProducer() {
  try {
    silpack::pipeline(1, [](auto&) {}, [](auto& ready) { ready[0].wait(); });
  } catch (const std::future_error& error) {
    return error.code() == std::future_errc::broken_promise;
  }
  return false;
}

bool failedProducer() {
  // The consumer must be able to use the first item while its producer is
  // still running. A missing second item should report the producer's error.
  std::promise<void> used;
  auto first = used.get_future();
  const auto produce = [&](auto& signals) {
    signals[0].finish();
    first.get();
    throw Failure{1};
  };
  bool released = false;
  try {
    silpack::pipeline(2, produce, [&](auto& items) {
      items[0].wait();
      used.set_value();
      try {
        items[1].wait();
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

bool taskLifetime() {
  unsigned finished = 0;
  {
    auto original = silpack::startTask([&] { ++finished; });
    silpack::Task<void> moved;
    moved = std::move(original);
    if (original.isStarted() || !moved.isStarted()) return false;
  }
  if (finished != 1) return false;
  const auto task = silpack::startTask([] { return 42; });
  int second = 0;
  auto reader = silpack::startTask([&] { second = task.get(); });
  const int first = task.get();
  reader.get();
  return first == 42 && second == 42;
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

// Some pieces of work come after the members have gone to sleep.
bool smallPieces() {
  for (std::size_t size = 1; size <= 5; ++size) {
    silpack::Team team(size);
    silpack::Array<unsigned> seen(1000);
    for (unsigned round = 1; round <= 3000; ++round) {
      if (round % 1000 == 0) std::this_thread::sleep_for(std::chrono::milliseconds(5));
      // As if it took longer and longer, so that more and more members take
      // part.
      team.run(round, [&](std::size_t share, std::size_t shares) {
        const auto [begin, end] = silpack::shareOf(seen.size(), share, shares, 16);
        for (std::size_t i = begin; i < end; ++i) ++seen[i];
      });
      if (seen[round % seen.size()] != round) return false;
    }
    if (std::ranges::any_of(seen, [](unsigned n) { return n != 3000; })) return false;
  }
  return true;
}

bool oneJobAtATime() {
  unsigned done = 0;
  {
    silpack::Assistant assistant;
    assistant.wait();  // there is nothing to wait for yet
    for (unsigned i = 0; i < 100; ++i) {
      assistant.start([&done] { ++done; });
      assistant.wait();
      if (done != i + 1) return false;
    }
    assistant.start([&done] {
      std::this_thread::sleep_for(std::chrono::milliseconds(5));
      ++done;
    });
  }
  return done == 101;  // the last job is finished before the assistant goes away
}

}  // namespace

void testParallel(Suite& suite) {
  suite.check(independentParts(), "serial and parallel indexed work");
  suite.check(reusablePool(), "worker exception order and reuse");
  suite.check(smallPieces(), "team that shares small pieces of work");
  suite.check(oneJobAtATime(), "assistant finishes each job");
  suite.check(cooperatingSections(), "barrier after one section fails");
  suite.check(publishedItems(), "pipeline publishes completed items");
  suite.check(shortProducer(), "pipeline cancels missing items on normal exit");
  suite.check(failedProducer(), "pipeline wakes consumer on producer failure");
  suite.check(taskLifetime(), "moved background task joins on destruction and shares results");
  suite.check(backgroundTask(), "background task exception");
}

}  // namespace tests
