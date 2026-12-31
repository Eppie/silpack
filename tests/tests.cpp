// No arguments run all small fixtures. --fast runs the component checks alone.
// Paths run the corpus benchmark. With --verify, also compare every byte
// with the corresponding .xpk archive, without modifying any files.

#include "suite.h"

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <exception>
#include <fstream>
#include <iterator>
#include <random>
#include <stdexcept>
#include <string>
#include <string_view>

#include "core/codec.h"
#include "files/all_formats.h"

namespace {

using silpack::Bytes;

struct Result {
  std::size_t bytes;
  bool passed;
};

Result measureRoundTrip(const char* name, const Bytes& data, const Bytes* reference = nullptr) {
  using Clock = std::chrono::steady_clock;
  const auto formats = silpack::allFormats();
  const auto start = Clock::now();
  const Bytes packed = silpack::compress(data, formats);
  const auto middle = Clock::now();
  const Bytes unpacked = silpack::decompress(packed, formats);
  const auto end = Clock::now();
  const bool identical = !reference || packed == *reference;
  const bool ok = unpacked == data && identical;
  const std::chrono::duration<double> encode = middle - start;
  const std::chrono::duration<double> decode = end - middle;
  const auto rate = [&](double seconds) {
    return seconds > 0 ? static_cast<double>(data.size()) / seconds : 0;
  };
  std::printf("%s  %s: %zu -> %zu  encode %.3f s (%.0f B/s)  decode %.3f s (%.0f B/s)\n",
              ok ? "ok  " : "FAIL", name, data.size(), packed.size(), encode.count(), rate(encode.count()),
              decode.count(), rate(decode.count()));
  if (unpacked != data) std::printf("      decoded bytes differ from input\n");
  if (!identical)
    std::printf("      archive differs from %s.xpk (%zu reference bytes)\n", name, reference->size());
  std::fflush(stdout);
  return {packed.size(), ok};
}

Bytes randomBytes(std::size_t size) {
  std::mt19937 generator(12345);
  Bytes data(size);
  for (auto& byte : data) byte = static_cast<std::uint8_t>(generator());
  return data;
}

Bytes readFile(const std::string& path) {
  std::ifstream file(path, std::ios::binary);
  if (!file) throw std::runtime_error("cannot open " + path);
  Bytes contents(std::istreambuf_iterator<char>(file), {});
  if (contents.empty()) throw std::runtime_error("empty file: " + path);
  return contents;
}

bool benchmark(int argc, char** argv) {
  const bool verify = std::string_view(argv[1]) == "--verify";
  const int first = verify ? 2 : 1;
  if (argc == first) throw std::invalid_argument("--verify needs at least one input file");
  bool ok = true;
  std::size_t total = 0;
  for (int i = first; i < argc; ++i) {
    const auto input = readFile(argv[i]);
    const auto reference = verify ? readFile(std::string(argv[i]) + ".xpk") : Bytes{};
    const auto result = measureRoundTrip(argv[i], input, verify ? &reference : nullptr);
    ok &= result.passed;
    total += result.bytes;
  }
  std::printf("Total compressed bytes: %zu\n", total);
  return ok;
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
  tests::testContainers(suite);
  tests::testModels(suite);
  tests::testExecutables(suite);
  tests::testText(suite);
  tests::testParallel(suite);
  tests::testProgress(suite);
  tests::testGif(suite);
  tests::testValidation(suite);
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
  passed_ &= measureRoundTrip(name, data).passed;
}

int main(int argc, char** argv) {
  try {
    const bool fast = argc == 2 && std::string_view(argv[1]) == "--fast";
    const bool ok = argc == 1 || fast ? runChecks(fast) : benchmark(argc, argv);
    return ok ? 0 : 1;
  } catch (const std::exception& error) {
    std::fprintf(stderr, "FAIL  %s\n", error.what());
    return 1;
  }
}
