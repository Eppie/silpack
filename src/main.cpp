#include <charconv>
#include <chrono>
#include <cstdio>
#include <exception>
#include <fstream>
#include <iterator>
#include <stdexcept>
#include <string>
#include <string_view>

#include "core/bytes.h"
#include "core/codec.h"
#include "files/all_formats.h"

namespace {

using silpack::Bytes;

Bytes readFile(const std::string& path) {
  std::ifstream file(path, std::ios::binary);
  if (!file) throw std::runtime_error("cannot open " + path);
  return Bytes(std::istreambuf_iterator<char>(file), {});
}

void writeFile(const std::string& path, const Bytes& data) {
  std::ofstream file(path, std::ios::binary);
  file.write(reinterpret_cast<const char*>(data.data()), static_cast<std::streamsize>(data.size()));
  file.close();
  if (!file) throw std::runtime_error("cannot write " + path);
}

void printUsage() {
  std::fputs(
      "usage: silpack c <input> <output>   compress\n"
      "       silpack d <input> <output> [max-bytes]   decompress (default limit 1 GiB)\n",
      stderr);
}

}  // namespace

int main(int argc, char** argv) {
  const std::string_view mode = argc > 1 ? argv[1] : "";
  if (!((mode == "c" && argc == 4) || (mode == "d" && (argc == 4 || argc == 5)))) {
    printUsage();
    return 2;
  }

  try {
    std::size_t limit = silpack::kDefaultDecodeLimit;
    if (argc == 5) {
      const std::string_view argument(argv[4]);
      const auto* end = argument.data() + argument.size();
      const auto parsed = std::from_chars(argument.data(), end, limit);
      if (parsed.ec != std::errc{} || parsed.ptr != end) throw std::invalid_argument("invalid byte limit");
    }
    const Bytes input = readFile(argv[2]);
    const silpack::FormatList formats = silpack::allFormats();
    const auto start = std::chrono::steady_clock::now();
    const Bytes output =
        mode == "c" ? silpack::compress(input, formats) : silpack::decompress(input, formats, limit);
    const std::chrono::duration<double> elapsed = std::chrono::steady_clock::now() - start;
    writeFile(argv[3], output);

    const auto originalBytes = mode == "c" ? input.size() : output.size();
    const double rate = elapsed.count() > 0 ? static_cast<double>(originalBytes) / elapsed.count() : 0;
    std::printf("%zu -> %zu bytes in %.3f s (%.0f B/s)\n", input.size(), output.size(), elapsed.count(),
                rate);
    return 0;
  } catch (const std::exception& error) {
    std::fprintf(stderr, "silpack: %s\n", error.what());
    return 1;
  }
}
