#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <vector>

#include "core/symbols/value_history.h"

#include "core/symbols/context_mixing_symbol_model.h"
#include "core/symbols/number_model.h"
#include "core/symbols/symbol_coder.h"
#include "files/samba/samba_gif.h"
#include "files/samba/pixel_neighbor_index.h"

namespace silpack::samba {

// Codes the pixels of pictures, in either direction. Most of the pictures are screenshots
// in shades of gray, so the same letters, buttons and icons keep coming back. That is why
// one coder should code them all.
//
// Areas of one color get a simple yes or no for each pixel: does it go on? The other
// pixels are predicted from the ones around them that are known already: those to the left
// and in the rows above. If there is a screenshot that a picture was made from, almost all
// that is left to say is where the picture differs from it.
class ScreenshotPixelCoder {
 public:
  explicit ScreenshotPixelCoder(SymbolCoder& coder) : coder_(coder) {}

  /// `picture` must have everything that readGifFrame() finds, and its screenshot if there is
  /// one. Codes the rest.
  void code(GifPicture& picture);
  /// Codes a screenshot, given as shades of gray that are all in `palette`.
  void codeScreenshot(Bytes& shades, std::size_t width, const Bytes& palette);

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
  void allowShade(std::uint8_t shade);
  /// The shades should be the same as `guesses`, if there are any.
  void codeShades(Bytes& shades, std::size_t width, const Bytes& guesses = {});
  /// Codes whether the guess for pixel `i` is right.
  bool codeIsRight(const Bytes& shades, std::size_t width, const Bytes& guesses, std::size_t i);

  static constexpr std::size_t kFlatContexts = 8;
  static constexpr std::size_t kShadeContexts = 54;
  static constexpr std::size_t kRightContexts = 6;

  SymbolCoder& coder_;
  NumberModel numbers_;
  SymbolModel flat_{{.bits = 1, .contexts = kFlatContexts, .tableBits = 18}};
  SymbolModel isRight_{{.bits = 1, .contexts = kRightContexts, .tableBits = 18}};
  // For a given local brightness and a count of bright samples, how
  // often does the pixel round down a shade, stay put or round up?
  ValueHistory coverage_, recentValues_;
  std::array<std::array<std::array<std::uint32_t, 3>, 17>, 256> rounding_{};
  ContextMixingSymbolModel shade_{{.bits = 8,
                                   .contexts = kShadeContexts,
                                   .hints = 10,
                                   .mixerContextSizes = {32, 64, 256, 256, 128, 16},
                                   .tableBits = 18,
                                   .forecasts = 2}};
  std::array<Memory, 5> memories_;
  PixelNeighborIndex pixelIndex_;

  Bytes isWrong_;                     // for each pixel, whether its guess was wrong
  std::array<bool, 512> possible_{};  // by the bits of a shade so far, after a leading 1
  std::uint64_t pictures_ = 0;        // how many came before
};

}  // namespace silpack::samba
