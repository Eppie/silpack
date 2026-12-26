#include "files/mozilla/mozilla_format.h"

#include <algorithm>
#include <array>
#include <future>
#include <memory>
#include <optional>
#include <string_view>
#include <utility>
#include <vector>

#include "core/symbols/symbol_coder.h"
#include "files/mozilla/charset_tables.h"
#include "files/mozilla/gif.h"
#include "files/mozilla/manifest_coder.h"
#include "files/mozilla/name_model.h"
#include "files/mozilla/object_coder.h"
#include "files/mozilla/package.h"
#include "files/mozilla/picture_coder.h"
#include "files/mozilla/text_model.h"

namespace silpack::mozilla {
namespace {

// Adds nothing to the shared model, but takes a lot less memory. That is enough for a few megabytes.
class SmallModel final : public FileModel {
 public:
  using FileModel::FileModel;
  int tableBits() const override { return 18; }
};

// Things of one kind, one after the other.
template <typename Model>
class Stream final : public FileFormat {
 public:
  std::unique_ptr<FileModel> makeModel(const History& history) const override {
    return std::make_unique<Model>(history);
  }
};

// Everything is coded in parts, which can all be coded at the same time. This order is also the
// order in the output.
enum Part : std::size_t {
  kTextPart,
  kOtherPart,
  // Pictures: everything but the pixels, and then those.
  kOutlinePart,
  kPixelPart,
  // Programs and libraries. Each part needs those before it.
  kNamePart,
  kConstantPart,
  kSymbolPart,
  kCodePart,
  kPointerPart,
  kDataPart,
  kCharsetPart,  // tables from among the constants and the data
  kParts
};

const FileFormat& formatOf(Part part) {
  static const Stream<TextModel> kText;
  static const Stream<NameModel> kNames;
  static const Stream<SmallModel> kOthers;
  switch (part) {
    case kTextPart: return kText;
    case kNamePart: return kNames;
    default: return kOthers;
  }
}

Bytes join(const std::vector<File*>& files) {
  Bytes all;
  for (const File* file : files) all.insert(all.end(), file->contents.begin(), file->contents.end());
  return all;
}

void split(ByteView all, const std::vector<File*>& files) {
  for (File* file : files) {
    std::copy_n(all.begin(), file->contents.size(), file->contents.begin());
    all = all.subspan(file->contents.size());
  }
}

constexpr int kSizeBits = 32;

Bytes encodeStream(const Bytes& bytes, Part part) {
  Bytes output;
  ArithmeticEncoder encoder(output);
  SymbolEncoder(encoder).codeEvenly(static_cast<std::uint32_t>(bytes.size()), kSizeBits);
  formatOf(part).encode(bytes, encoder);
  encoder.finish();
  return output;
}

Bytes decodeStream(ByteView input, Part part) {
  ArithmeticDecoder decoder(input);
  const std::size_t size = SymbolDecoder(decoder).codeEvenly(0, kSizeBits);
  return formatOf(part).decode(decoder, size);
}

/// Runs a stage of ObjectCoder.
template <typename Stage>
Bytes encodeStage(Stage stage) {
  Bytes output;
  ArithmeticEncoder encoder(output);
  SymbolEncoder symbols(encoder);
  stage(symbols);
  encoder.finish();
  return output;
}

template <typename Stage>
void decodeStage(ByteView input, Stage stage) {
  ArithmeticDecoder decoder(input);
  SymbolDecoder symbols(decoder);
  stage(symbols);
}

Bytes encodePictures(Package& package, Part part) {
  std::vector<Gif> pictures;
  for (const File* file : package.filesOf(Kind::kPicture))
    pictures.push_back(unpackGif(file->contents).value());
  if (part == kOutlinePart) {
    Bytes outlines;
    for (const Gif& picture : pictures)
      outlines.insert(outlines.end(), picture.outline.begin(), picture.outline.end());
    return encodeStream(outlines, part);
  }
  return encodeStage([&](SymbolCoder& symbols) {
    PictureCoder coder(symbols);
    for (Gif& picture : pictures) {
      for (GifFrame& frame : picture.frames) coder.code(frame);
    }
  });
}

void decodePictures(Package& package, ByteView outlinePart, ByteView pixelPart) {
  const Bytes outlines = decodeStream(outlinePart, kOutlinePart);
  decodeStage(pixelPart, [&](SymbolCoder& symbols) {
    PictureCoder coder(symbols);
    ByteView rest = outlines;
    for (File* file : package.filesOf(Kind::kPicture)) {
      Gif picture = readOutline(rest);
      for (GifFrame& frame : picture.frames) coder.code(frame);
      file->contents = packGif(picture);
    }
  });
}

Bytes encodePart(Package& package, Part part) {
  switch (part) {
    case kTextPart: return encodeStream(join(package.filesOf(Kind::kText)), part);
    case kOtherPart: return encodeStream(join(package.filesOf(Kind::kOther)), part);
    case kOutlinePart:
    case kPixelPart: return encodePictures(package, part);
    default: break;
  }
  ObjectCoder objects(package.filesOf(Kind::kObject));
  objects.readLibraries();
  Bytes constants;
  Bytes data;
  std::vector<CharsetTable> constantTables;
  std::vector<CharsetTable> dataTables;
  if (part == kConstantPart || part == kDataPart || part == kCharsetPart) {
    constants = objects.takeConstants();
    data = objects.takeRest();
    constantTables = takeCharsetTables(constants);
    dataTables = takeCharsetTables(data);
  }
  switch (part) {
    case kNamePart: return encodeStream(objects.takeNames(), part);
    case kConstantPart: return encodeStream(constants, part);
    case kSymbolPart:
      return encodeStage([&](SymbolCoder& coder) {
        objects.codeSymbols(coder, objects.takeNames(), objects.takeConstants());
      });
    case kCodePart: return encodeStage([&](SymbolCoder& coder) { objects.codeInstructions(coder); });
    case kPointerPart: return encodeStage([&](SymbolCoder& coder) { objects.codePointers(coder); });
    case kDataPart: return encodeStream(data, part);
    default:
      return encodeStage([&](SymbolCoder& symbols) {
        CharsetCoder coder(symbols);
        coder.code(constantTables);
        coder.code(dataTables);
      });
  }
}

/// Adds something that is compressed already.
void appendPart(ByteView part, SymbolEncoder& output) {
  output.codeEvenly(static_cast<std::uint32_t>(part.size()), kSizeBits);
  for (const std::uint8_t byte : part) output.codeEvenly(byte, 8);
}

Bytes readPart(SymbolDecoder& input) {
  Bytes part(input.codeEvenly(0, kSizeBits));
  for (std::uint8_t& byte : part) byte = static_cast<std::uint8_t>(input.codeEvenly(0, 8));
  return part;
}

}  // namespace

bool MozillaFormat::matches(ByteView input) const {
  constexpr std::string_view kFirstName = "mozilla/";
  return input.size() > kFirstName.size() && std::equal(kFirstName.begin(), kFirstName.end(), input.begin());
}

// First comes one bit that says whether the input could be taken apart.
void MozillaFormat::encode(ByteView input, ArithmeticEncoder& encoder) const {
  SymbolEncoder symbols(encoder);
  std::optional<Package> package = unpack(input);
  symbols.codeEvenly(package.has_value(), 1);
  if (!package) return FileFormat::encode(input, encoder);

  std::array<std::future<Bytes>, kParts> parts;
  for (std::size_t i = 0; i < kParts; ++i) {
    parts[i] =
        std::async(std::launch::async, [&package, i] { return encodePart(*package, static_cast<Part>(i)); });
  }
  for (auto& part : parts) part.wait();
  ManifestCoder(symbols).code(*package);
  for (auto& part : parts) appendPart(part.get(), symbols);
}

Bytes MozillaFormat::decode(ArithmeticDecoder& decoder, std::size_t size) const {
  SymbolDecoder symbols(decoder);
  if (symbols.codeEvenly(0, 1) == 0) return FileFormat::decode(decoder, size);

  Package package;
  ManifestCoder(symbols).code(package);
  std::array<Bytes, kParts> parts;
  for (Bytes& part : parts) part = readPart(symbols);

  const auto restoreFiles = [&](Part part, Kind kind) {
    return std::async(std::launch::async,
                      [&, part, kind] { split(decodeStream(parts[part], part), package.filesOf(kind)); });
  };
  auto text = restoreFiles(kTextPart, Kind::kText);
  auto pictures = std::async(std::launch::async,
                             [&] { decodePictures(package, parts[kOutlinePart], parts[kPixelPart]); });
  auto others = restoreFiles(kOtherPart, Kind::kOther);

  const auto objectFiles = package.filesOf(Kind::kObject);
  ObjectCoder objects(objectFiles);
  auto names = std::async(std::launch::async, [&] { return decodeStream(parts[kNamePart], kNamePart); });
  std::vector<CharsetTable> constantTables;
  std::vector<CharsetTable> dataTables;
  decodeStage(parts[kCharsetPart], [&](SymbolCoder& symbols) {
    CharsetCoder coder(symbols);
    coder.code(constantTables);
    coder.code(dataTables);
  });
  Bytes constants = decodeStream(parts[kConstantPart], kConstantPart);
  putCharsetTables(constants, constantTables);
  decodeStage(parts[kSymbolPart],
              [&](SymbolCoder& coder) { objects.codeSymbols(coder, names.get(), constants); });
  decodeStage(parts[kCodePart], [&](SymbolCoder& coder) { objects.codeInstructions(coder); });
  decodeStage(parts[kPointerPart], [&](SymbolCoder& coder) { objects.codePointers(coder); });
  Bytes data = decodeStream(parts[kDataPart], kDataPart);
  putCharsetTables(data, dataTables);
  objects.putRest(data);
  objects.moveTo(objectFiles);
  text.get();
  pictures.get();
  others.get();
  return pack(package);
}

}  // namespace silpack::mozilla
