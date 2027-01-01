#include <charconv>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <exception>
#include <memory>
#include <optional>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>

#include "core/bytes.h"
#include "core/codec.h"
#include "core/fail.h"
#include "files/all_formats.h"
#include "progress_display.h"

namespace {

using silpack::Bytes;
using silpack::fail;

[[noreturn]] void fileError(const char* message, const char* path) {
  std::string detail(message);
  detail += path;
  fail(detail.c_str());
}

Bytes readFile(const char* path) {
  std::unique_ptr<std::FILE, decltype(&std::fclose)> file(std::fopen(path, "rb"), std::fclose);
  if (!file) fileError("cannot open ", path);
  // A block at a time, including for pipes that cannot report their size.
  Bytes data;
  constexpr std::size_t kBlock = 65536;
  for (;;) {
    const auto start = data.size();
    data.resize(start + kBlock);
    const auto n = std::fread(data.data() + start, 1, kBlock, file.get());
    if (n < kBlock) {
      if (std::ferror(file.get())) fileError("cannot read ", path);
      data.resize(start + n);
      return data;
    }
  }
}

void writeFile(const char* path, const Bytes& data) {
  std::FILE* const file = std::fopen(path, "wb");
  if (file) {
    const bool written = data.empty() || std::fwrite(data.data(), 1, data.size(), file) == data.size();
    if (std::fclose(file) == 0 && written) return;
  }
  fileError("cannot write ", path);
}

void printUsage() {
  std::fputs(
      "usage: silpack [-v] [-g] c <input> <output>   compress\n"
      "       silpack [-v] d <input> <output> [max-bytes]   decompress (default limit 1 GiB)\n"
      "  -v   show progress, time left and the compression ratio so far\n"
      "  -g   use the generic model, without the models for particular files\n",
      stderr);
}

}  // namespace

int main(int argc, char** argv) {
  std::span arguments(argv + 1, argv + argc);
  bool verbose = false, generic = false;
  for (; !arguments.empty(); arguments = arguments.subspan(1)) {
    const std::string_view option(arguments[0]);
    if (option == "-v") verbose = true;
    else if (option == "-g") generic = true;
    else break;
  }
  const std::size_t count = arguments.size();
  const std::string_view mode = count > 0 ? arguments[0] : "";
  if (!((mode == "c" && count == 3) || (mode == "d" && !generic && (count == 3 || count == 4)))) {
    printUsage();
    return 2;
  }

#if defined(__cpp_exceptions)
  try {
#endif
    std::size_t limit = silpack::kDefaultDecodeLimit;
    if (count == 4) {
      const std::string_view argument(arguments[3]);
      const auto* end = argument.data() + argument.size();
      const auto parsed = std::from_chars(argument.data(), end, limit);
      if (parsed.ec != std::errc{} || parsed.ptr != end) fail<std::invalid_argument>("invalid byte limit");
    }
    const Bytes input = readFile(arguments[1]);
    const silpack::FormatList formats = generic ? silpack::FormatList{} : silpack::allFormats();
    std::optional<ProgressDisplay> display;
    if (verbose) {
      const char* slash = std::strrchr(arguments[1], '/');
      display.emplace(slash ? slash + 1 : arguments[1], mode == "c");
    }
    const auto start = std::chrono::steady_clock::now();
    const Bytes output =
        mode == "c" ? silpack::compress(input, formats) : silpack::decompress(input, formats, limit);
    const std::chrono::duration<double> elapsed = std::chrono::steady_clock::now() - start;
    display.reset();
    writeFile(arguments[2], output);

    const auto originalBytes = mode == "c" ? input.size() : output.size();
    const double rate = elapsed.count() > 0 ? static_cast<double>(originalBytes) / elapsed.count() : 0;
    std::printf("%zu -> %zu bytes in %.3f s (%.0f B/s)\n", input.size(), output.size(), elapsed.count(),
                rate);
    return 0;
#if defined(__cpp_exceptions)
  } catch (const std::exception& error) {
    std::fprintf(stderr, "silpack: %s\n", error.what());
    return 1;
  }
#endif
}
