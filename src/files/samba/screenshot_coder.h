#pragma once

#include <cstddef>
#include <optional>

#include "core/symbols/number_model.h"
#include "core/symbols/symbol_coder.h"
#include "files/samba/screenshot_pixel_coder.h"
#include "files/samba/screenshot.h"

namespace silpack::samba {

// Codes screenshots, in either direction. They have the same fonts and buttons, so one coder
// should code them all.
class ScreenshotCoder {
 public:
  explicit ScreenshotCoder(SymbolCoder& coder) : coder_(coder), pixels_(coder) {}

  /// Codes the screenshot of a picture of this size, or that there is none.
  void code(std::optional<Screenshot>& screenshot, std::size_t width, std::size_t height);

 private:
  void codeAxis(Screenshot::Axis& axis, std::size_t pixels);
  /// Afterward, the palette is in order.
  void codePalette(Bytes& palette);

  SymbolCoder& coder_;
  NumberModel numbers_;
  SymbolModel exists_{{.bits = 1, .contexts = 1, .tableBits = 8}};
  SymbolModel isInPalette_{{.bits = 1, .contexts = 1, .tableBits = 12}};
  ScreenshotPixelCoder pixels_;
};

}  // namespace silpack::samba
