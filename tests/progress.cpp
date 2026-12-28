#include "core/progress.h"

#include <cstdint>

#include "core/codec.h"
#include "suite.h"

namespace tests {
namespace {

// Reporting must not change an archive, and must account for all of it.
bool unchangedArchive() {
  using namespace silpack;
  Bytes input(3000);
  for (std::size_t i = 0; i < input.size(); ++i) input[i] = static_cast<std::uint8_t>(i * i >> 5);
  const Bytes plain = compress(input, {});
  progress::enable();
  const Bytes reported = compress(input, {});
  const auto end = progress::report();
  const auto coded = progress::detail::coded.load();
  const bool restored = decompress(reported, {}) == input;
  progress::detail::enabled.store(false);
  // The three bytes of the header and the final byte are not counted.
  return plain == reported && restored && end.started && coded + 4 == static_cast<std::int64_t>(plain.size());
}

bool separateStreams() {
  using namespace silpack;
  progress::enable();
  progress::begin(100);
  bool ok = !progress::report().started;
  {
    progress::Stream training(4, "training");
    training.advance();
    const auto now = progress::report();
    ok &= now.stage != nullptr && now.stageDone == 0.25 && !now.started && now.secondsLeft < 0;
  }
  {
    progress::Stream first(60), second(40);
    first.advance(60);
    // Nothing is known about the time that the second one needs.
    ok &= progress::report().secondsLeft < 0;
    second.advance(40);
    ok &= progress::report().secondsLeft == 0;
    progress::addCoded(25);
    ok &= progress::report().original == 100 && progress::report().coded == 25;
  }
  ok &= progress::report().original == 100 && progress::report().coded == 25;
  {
    // A stage only shows while nothing is being coded.
    progress::Stream matching(2, "matching"), text(10);
    ok &= progress::report().stage != nullptr;
    text.advance(5);
    ok &= progress::report().stage == nullptr;
    text.advance(5);
    ok &= progress::report().stage != nullptr;
  }
  progress::detail::enabled.store(false);
  return ok;
}

}  // namespace

void testProgress(Suite& suite) {
  suite.check(unchangedArchive(), "progress reporting leaves the archive unchanged");
  suite.check(separateStreams(), "progress of training and of parallel streams");
}

}  // namespace tests
