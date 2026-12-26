#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <vector>

#include "core/symbols/number_model.h"
#include "core/symbols/symbol_coder.h"
#include "files/samba/gif.h"
#include "files/samba/similar_pixels.h"

namespace silpack::samba {

// Codes the pixels of pictures, in either direction. Most of the pictures are screenshots
// in shades of gray, so the same letters, buttons and icons keep coming back. That is why
// one coder should code them all.
//
// Areas of one color get a simple yes or no for each pixel: does it go on? The other
// pixels are predicted from the ones around them that are known already: those to the left
// and in the rows above.
class PictureCoder {
 public:
  explicit PictureCoder(SymbolCoder& coder) : coder_(coder) {}

  /// `picture` must have everything that readGifFrame() finds. Codes the rest.
  void code(GifPicture& picture);

 private:
  // Remembers which shade followed in a situation last time.
  class Memory {
   public:
    std::uint16_t& operator[](std::uint64_t situation) { return shades_[situation >> (64 - kBits)]; }

   private:
    static constexpr int kBits = 22;
    std::vector<std::uint16_t> shades_ = std::vector<std::uint16_t>(std::size_t{1} << kBits);  // 0 is none
  };

  void codePacking(GifPicture& picture);
  void codeShades(Bytes& shades, std::size_t width);

  static constexpr std::size_t kFlatContexts = 8;
  static constexpr std::size_t kShadeContexts = 41;

  SymbolCoder& coder_;
  NumberModel numbers_;
  SymbolModel flat_{{.bits = 1, .contexts = kFlatContexts, .tableBits = 18}};
  SymbolModel shade_{
      {.bits = 8, .contexts = kShadeContexts, .tableBits = 20, .guides = 2, .learningRate = 0.001f}};
  std::array<Memory, 5> memories_;
  SimilarPixels similarPixels_;

  std::array<bool, 512> possible_{};  // by the bits of a shade so far, after a leading 1
  std::uint64_t pictures_ = 0;        // how many came before
};

}  // namespace silpack::samba
