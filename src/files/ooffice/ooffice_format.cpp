#include "files/ooffice/ooffice_format.h"

#include <algorithm>
#include <iterator>
#include <optional>
#include <span>
#include <vector>

#include "core/model/blended_predictor.h"
#include "core/symbols/number_model.h"
#include "core/symbols/symbol_coder.h"
#include "files/ooffice/code_coder.h"
#include "files/ooffice/code_listing.h"
#include "files/ooffice/pe_image.h"
#include "files/ooffice/relocations.h"
#include "files/ooffice/stack_analysis.h"

namespace silpack::ooffice {
namespace {

using Places = std::vector<std::uint32_t>;

// Predicts bytes the way it is done for files that nothing is known about.
class ByteModel {
 public:
  int bits() const { return 8; }
  Probability p1() const { return predictor_.p1(); }
  void update(int bit) { predictor_.update(bit); }

 private:
  FileFormat format_;
  BlendedPredictor predictor_{format_};
};

// Codes a whole program, in either direction. For the decompressor, the image starts out empty.
class ProgramCoder {
 public:
  ProgramCoder(SymbolCoder& coder, std::span<std::uint8_t> image) : coder_(coder), image_(image) {}

  void encode() { code(true); }
  void decode() { code(false); }

 private:
  void code(bool isEncoding) {
    codeBytes(0, PeImage::kHeaderSize);
    layout_ = *PeImage::parse(image_, image_.size());

    // Everything but the code and the relocations, which follow from the rest.
    std::optional<Places> relocations;
    if (isEncoding)
      relocations = readRelocations(image_.subspan(layout_.relocationsStart, layout_.relocationsSize));
    const bool omitsRelocations = coder_.codeEvenly(relocations.has_value(), 1);
    std::uint32_t position = PeImage::kHeaderSize;
    for (const PeImage::Section& section : layout_.sections) {
      codeBytes(position, section.start);
      position = section.end;
      if (section.isCode) continue;
      const bool hasRelocations = omitsRelocations && layout_.relocationsStart >= section.start &&
                                  layout_.relocationsStart < section.end;
      const std::uint32_t skipped = hasRelocations ? layout_.relocationsStart : section.end;
      codeBytes(section.start, skipped);
      codeBytes(hasRelocations ? skipped + layout_.relocationsSize : skipped, section.end);
    }
    codeBytes(position, static_cast<std::uint32_t>(image_.size()));

    Places places = codeInstructions(isEncoding);
    if (!omitsRelocations) return;
    findAddresses(places);
    std::sort(places.begin(), places.end());
    places = codeExceptions(places, relocations.value_or(Places{}));
    const Bytes table = writeRelocations(places);
    std::copy_n(table.begin(), std::min<std::size_t>(table.size(), layout_.relocationsSize),
                image_.begin() + layout_.relocationsStart);
  }

  void codeBytes(std::uint32_t start, std::uint32_t end) {
    for (std::uint32_t i = start; i < end; ++i)
      image_[i] = static_cast<std::uint8_t>(coder_.codeWith(bytes_, image_[i]));
  }

  /// Returns where the code holds addresses.
  Places codeInstructions(bool isEncoding) {
    if (!isEncoding) return codeSections(&coder_, nullptr);
    CodeCoder dryRun(nullptr, layout_, image_, nullptr);
    for (const PeImage::Section& section : layout_.sections) {
      if (section.isCode) dryRun.codeSection(section);
    }
    const StackAnalysis stack(image_, layout_.base, dryRun.listing());
    const CodeCoder::Facts facts{dryRun.listing(), stack};
    return codeSections(&coder_, &facts);
  }

  Places codeSections(SymbolCoder* coder, const CodeCoder::Facts* facts) {
    CodeCoder code(coder, layout_, image_, facts);
    for (const PeImage::Section& section : layout_.sections) {
      if (section.isCode) code.codeSection(section);
    }
    return code.addresses();
  }

  /// Adds the places of numbers outside the code that look like addresses.
  void findAddresses(Places& places) const {
    for (const PeImage::Section& section : layout_.sections) {
      if (section.isCode || section.address != section.start) continue;
      const std::uint32_t end = std::min(
          section.end, section.start <= layout_.relocationsStart ? layout_.relocationsStart : section.end);
      for (std::uint32_t at = section.start; at + 4 <= end; at += 4) {
        if (layout_.isAddress(readWord(image_, at))) places.push_back(at);
      }
    }
  }

  /// Corrects places that were `found`, given the real ones.
  Places codeExceptions(const Places& found, const Places& real) {
    Places missing, wrong, result, corrected;
    std::set_difference(real.begin(), real.end(), found.begin(), found.end(), std::back_inserter(missing));
    std::set_difference(found.begin(), found.end(), real.begin(), real.end(), std::back_inserter(wrong));
    codePlaces(missing);
    codePlaces(wrong);
    std::set_difference(found.begin(), found.end(), wrong.begin(), wrong.end(), std::back_inserter(result));
    std::merge(result.begin(), result.end(), missing.begin(), missing.end(), std::back_inserter(corrected));
    return corrected;
  }

  void codePlaces(Places& places) {
    places.resize(
        static_cast<std::size_t>(numbers_.code(coder_, static_cast<std::int64_t>(places.size()), 1)));
    std::int64_t last = 0, step = 0;
    for (std::uint32_t& place : places) {
      step = numbers_.code(coder_, place - last, 2, static_cast<std::uint64_t>(step));
      last += step;
      place = static_cast<std::uint32_t>(last);
    }
  }

  SymbolCoder& coder_;
  std::span<std::uint8_t> image_;
  PeImage layout_;
  ByteModel bytes_;
  NumberModel numbers_{12};
};

}  // namespace

bool OofficeFormat::matches(ByteView input) const {
  return input.size() >= PeImage::kHeaderSize &&
         PeImage::parse(input.first(PeImage::kHeaderSize), input.size()).has_value();
}

void OofficeFormat::encode(ByteView input, ArithmeticEncoder& encoder) const {
  SymbolEncoder symbols(encoder);
  Bytes image(input.begin(), input.end());
  ProgramCoder(symbols, image).encode();
}

Bytes OofficeFormat::decode(ArithmeticDecoder& decoder, std::size_t size) const {
  SymbolDecoder symbols(decoder);
  Bytes image(size);
  ProgramCoder(symbols, image).decode();
  return image;
}

}  // namespace silpack::ooffice
