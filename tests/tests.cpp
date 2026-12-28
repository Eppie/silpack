// No arguments run all small fixtures. --fast runs the component checks alone.
// Otherwise, round-trip each named corpus file and print its timings.

#include "suite.h"

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <fstream>
#include <iterator>
#include <random>
#include <string_view>

#include "core/codec.h"
#include "files/all_formats.h"

namespace {

using silpack::Bytes;

bool roundTrips(const char* name, const Bytes& data) {
  using Clock = std::chrono::steady_clock;
  const auto formats = silpack::allFormats();
  const auto start = Clock::now();
  const Bytes packed = silpack::compress(data, formats);
  const auto middle = Clock::now();
  const Bytes unpacked = silpack::decompress(packed, formats);
  const auto end = Clock::now();
  const bool ok = unpacked == data;
  const std::chrono::duration<double> encode = middle - start;
  const std::chrono::duration<double> decode = end - middle;
  const auto rate = [&](double seconds) {
    return seconds > 0 ? static_cast<double>(data.size()) / seconds : 0;
  };
  std::printf("%s  %s: %zu -> %zu  encode %.3f s (%.0f B/s)  decode %.3f s (%.0f B/s)\n",
              ok ? "ok  " : "FAIL", name, data.size(), packed.size(), encode.count(), rate(encode.count()),
              decode.count(), rate(decode.count()));
  return ok;
}

Bytes randomBytes(std::size_t size) {
  std::mt19937 generator(12345);
  Bytes data(size);
  for (auto& byte : data) byte = static_cast<std::uint8_t>(generator());
  return data;
}

bool benchmarkFile(const char* path) {
  std::ifstream file(path, std::ios::binary);
  const Bytes contents(std::istreambuf_iterator<char>(file), {});
  if (contents.empty()) {
    std::printf("FAIL  %s: missing, empty or a folder\n", path);
    return false;
  }
  return roundTrips(path, contents);
}

bool runChecks(bool fast) {
  tests::Suite suite;
  if (!fast) {
    suite.roundTrip("empty", {});
    suite.roundTrip("one byte", {'<'});
    suite.roundTrip("all zeros", Bytes(100000, 0x00));
    suite.roundTrip("all ones", Bytes(100000, 0xFF));
    suite.roundTrip("random", randomBytes(100000));
  }
  tests::testModels(suite);
  tests::testExecutables(suite);
  tests::testText(suite);
  tests::testFormats(suite);
  if (!fast) {
    tests::roundTripText(suite);
    tests::roundTripFormats(suite);
  }
  return suite.passed();
}

}  // namespace

void tests::Suite::check(bool passed, const char* name) {
  std::printf("%s  %s\n", passed ? "ok  " : "FAIL", name);
  passed_ &= passed;
}

void tests::Suite::roundTrip(const char* name, const silpack::Bytes& data) {
  passed_ &= roundTrips(name, data);
}

int main(int argc, char** argv) {
  const bool fast = argc == 2 && std::string_view(argv[1]) == "--fast";
  if (argc == 1 || fast) return runChecks(fast) ? 0 : 1;
  bool ok = true;
  for (int i = 1; i < argc; ++i) ok &= benchmarkFile(argv[i]);
  return ok ? 0 : 1;
}
