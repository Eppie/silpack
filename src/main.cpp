#include <chrono>
#include <cstdio>
#include <exception>
#include <fstream>
#include <iterator>
#include <stdexcept>
#include <string>
#include <string_view>

#include "bytes.h"
#include "codec.h"

namespace {

using xmlpack::Bytes;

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
      "usage: xmlpack c <input> <output>   compress\n"
      "       xmlpack d <input> <output>   decompress\n",
      stderr);
}

}  // namespace

int main(int argc, char** argv) {
  const std::string_view mode = argc == 4 ? argv[1] : "";
  if (mode != "c" && mode != "d") {
    printUsage();
    return 2;
  }

  try {
    const Bytes input = readFile(argv[2]);
    const auto start = std::chrono::steady_clock::now();
    const Bytes output = mode == "c" ? xmlpack::compress(input) : xmlpack::decompress(input);
    const std::chrono::duration<double> elapsed = std::chrono::steady_clock::now() - start;
    writeFile(argv[3], output);

    std::printf("%zu -> %zu bytes in %.2f s\n", input.size(), output.size(), elapsed.count());
    return 0;
  } catch (const std::exception& error) {
    std::fprintf(stderr, "xmlpack: %s\n", error.what());
    return 1;
  }
}
