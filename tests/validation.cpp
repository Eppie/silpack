#include "suite.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <stdexcept>

#include "core/codec.h"
#include "core/symbols/symbol_coder.h"
#include "symbols.h"

namespace tests {
namespace {

using namespace silpack;

template <typename Action>
bool rejects(Action action) {
  try {
    action();
  } catch (const std::runtime_error&) {
    return true;
  }
  return false;
}

// Use a tiny format whose output is independent of the declared size.
// This exercises framing without allocating a statistical model.
bool archiveFraming() {
  const std::array formats = {FileFormat{[](ByteView, ArithmeticEncoder&) { return true; },
                                         [](ArithmeticDecoder&, std::size_t) { return Bytes{42}; }}};
  const Bytes input{42};
  const Bytes archive = compress(input, formats);
  if (archive != Bytes{17, 1} || decompress(archive, formats, 1) != input) return false;
  if (!rejects([&] { decompress(archive, formats, 0); })) return false;
  const Bytes invalid[] = {{},         {0x80},  {0x91, 0, 1},
                           {17},       {17, 0}, {17, 2},
                           {17, 1, 1}, {33, 1}, {0x91, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 2, 1}};
  for (const auto& bytes : invalid)
    if (!rejects([&] { decompress(bytes, formats); })) return false;
  return true;
}

bool arithmeticFraming() {
  // Exercise every register fill length, including streams shorter than eight bytes.
  for (std::size_t bits = 0; bits <= 128; ++bits) {
    Bytes bytes;
    ArithmeticEncoder encoder(bytes);
    for (std::size_t i = 0; i < bits; ++i) encoder.encode(i % 3 == 0, 0x55555555u);
    encoder.finish();
    ArithmeticDecoder decoder(bytes);
    for (std::size_t i = 0; i < bits; ++i)
      if (decoder.decode(0x55555555u) != (i % 3 == 0)) return false;
    decoder.finish();
    // Read past the last legal lookahead bit even if the input ended in
    // a sequence of symbols with very high probability.
    if (!rejects([&] {
          for (int i = 0; i < 64; ++i) decoder.decode(1u << 31);
        }))
      return false;
  }
  return true;
}

bool literalStreams() {
  const Bytes input(27, 0xA5);
  const auto bytes = encodeSymbols([&](SymbolEncoder& encoder) { encoder.writeStream(input); });
  ArithmeticDecoder decoder(bytes);
  if (SymbolDecoder(decoder).readStream() != input) return false;
  decoder.finish();
  const auto forged = encodeSymbols([](SymbolEncoder& encoder) { encoder.codeEvenly(999999, 32); });
  return rejects([&] { decodeSymbols(forged, [](SymbolDecoder& in) { return in.readStream(); }); }) &&
         rejects([&] {
           ArithmeticDecoder limited(bytes, input.size() - 1);
           SymbolDecoder(limited).readStream();
         });
}

}  // namespace

void testValidation(Suite& suite) {
  suite.check(archiveFraming(), "archive size, output limit and canonical headers");
  suite.check(arithmeticFraming(), "arithmetic terminator and bounded lookahead");
  suite.check(literalStreams(), "embedded stream length and remaining input");
}

}  // namespace tests
