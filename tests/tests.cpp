// Round-trips the files given as arguments, or a few small edge cases if there are none.

#include <cstdio>
#include <fstream>
#include <iterator>
#include <random>
#include <string>

#include "core/bytes.h"
#include "core/codec.h"
#include "files/all_formats.h"

namespace {

using silpack::Bytes;

bool roundTrips(const std::string& name, const Bytes& data) {
  const Bytes packed = silpack::compress(data, silpack::allFormats());
  const bool ok = silpack::decompress(packed, silpack::allFormats()) == data;
  std::printf("%s  %s: %zu -> %zu\n", ok ? "ok  " : "FAIL", name.c_str(), data.size(), packed.size());
  return ok;
}

Bytes randomBytes(std::size_t size) {
  std::mt19937 generator(12345);
  Bytes data(size);
  for (auto& byte : data) byte = static_cast<std::uint8_t>(generator());
  return data;
}

}  // namespace

int main(int argc, char** argv) {
  bool ok = true;
  if (argc == 1) {
    ok &= roundTrips("empty", {});
    ok &= roundTrips("one byte", {'<'});
    ok &= roundTrips("all zeros", Bytes(100000, 0x00));
    ok &= roundTrips("all ones", Bytes(100000, 0xFF));
    ok &= roundTrips("random", randomBytes(100000));
  }
  for (int i = 1; i < argc; ++i) {
    std::ifstream file(argv[i], std::ios::binary);
    ok &= file.good() && roundTrips(argv[i], Bytes(std::istreambuf_iterator<char>(file), {}));
  }
  return ok ? 0 : 1;
}
