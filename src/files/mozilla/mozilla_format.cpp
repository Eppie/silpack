#include "files/mozilla/mozilla_format.h"

#include <algorithm>
#include <array>
#include <future>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string_view>
#include <utility>
#include <vector>

#include "core/model/blended_predictor.h"
#include "core/symbols/symbol_coder.h"
#include "files/mozilla/binary_model.h"
#include "files/mozilla/charset_tables.h"
#include "files/mozilla/gif.h"
#include "files/mozilla/interface_coder.h"
#include "files/mozilla/interface_names.h"
#include "files/mozilla/manifest_coder.h"
#include "files/mozilla/name_model.h"
#include "files/mozilla/object_coder.h"
#include "files/mozilla/package.h"
#include "files/mozilla/picture_coder.h"
#include "files/mozilla/png.h"
#include "files/mozilla/text_model.h"
#include "files/mozilla/type_library.h"
#include "files/mozilla/word_list.h"

namespace silpack::mozilla {
namespace {

// Adds nothing to the shared model, but takes a lot less memory. That is enough for a few megabytes.
class SmallModel final : public FileModel {
 public:
  using FileModel::FileModel;
  int tableBits() const override { return 18; }
};

// Things of one kind, one after the other, and something else that resembles them.
template <typename Model>
class Stream final : public FileFormat {
 public:
  explicit Stream(ByteView example) : example_(example) {}

  std::unique_ptr<FileModel> makeModel(const History& history) const override {
    return std::make_unique<Model>(history);
  }
  Bytes example() const override { return {example_.begin(), example_.end()}; }

 private:
  ByteView example_;
};

// Everything is coded in parts, which can all be coded at the same time. This order is also the
// order in the output.
enum Part : std::size_t {
  kTextPart,
  kOtherPart,
  // Pictures: everything but the pixels, and then those.
  kOutlinePart,
  kPixelPart,
  // Interfaces: everything but their ids, and then those, which need the constants.
  kInterfacePart,
  kIdPart,
  // Programs and libraries. The names resemble those of the interfaces, the constants have words
  // from the text, and the data resembles the constants.
  kNamePart,
  kConstantPart,
  kDataPart,
  kCharsetPart,  // tables from among the constants and the data
  // Each of these needs those before it, and the names. The pointers need the constants, too.
  kSymbolPart,
  kCodePart,
  kPointerPart,
  kParts
};

std::unique_ptr<FileFormat> formatOf(Part part, ByteView example) {
  switch (part) {
    case kNamePart: return std::make_unique<Stream<NameModel>>(example);
    case kConstantPart:
    case kDataPart: return std::make_unique<Stream<BinaryModel>>(example);
    default: return std::make_unique<Stream<SmallModel>>(example);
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

// An extra flag for each PNG says whether its pixels could be exposed.
Bytes takeOther(const std::vector<File*>& files) {
  Bytes all;
  for (const File* file : files) {
    std::optional<Bytes> expanded;
    if (file->extension() == "png") {
      expanded = expandPng(file->contents);
      all.push_back(expanded.has_value());
    }
    const auto& contents = expanded ? *expanded : file->contents;
    all.insert(all.end(), contents.begin(), contents.end());
  }
  return all;
}

void putOther(ByteView stream, const std::vector<File*>& files) {
  for (File* file : files) {
    if (file->extension() == "png") {
      if (stream.empty()) throw std::runtime_error("missing PNG flag");
      const bool expanded = stream.front() != 0;
      stream = stream.subspan(1);
      if (expanded) {
        file->contents = restorePng(stream, file->contents.size());
        continue;
      }
    }
    const auto size = file->contents.size();
    if (size > stream.size()) throw std::runtime_error("truncated Mozilla file");
    std::ranges::copy(stream.first(size), file->contents.begin());
    stream = stream.subspan(size);
  }
}

// The manifest tells us where each file ends, and whether to expect code or markup.
class TextStream final : public FileFormat {
 public:
  explicit TextStream(Package& package) : files_(package.filesOf(Kind::kText)) {}

  std::unique_ptr<FileModel> makeModel(const History& history) const override {
    return std::make_unique<TextModel>(history, files_);
  }
  Bytes compress() const {
    Bytes output;
    ArithmeticEncoder encoder(output);
    encode(join(files_), encoder);
    encoder.finish();
    return output;
  }
  void decompress(ByteView input) const {
    std::size_t size = 0;
    for (const File* file : files_) size += file->contents.size();
    ArithmeticDecoder decoder(input);
    Bytes text = decode(decoder, size);
    split(text, files_);
  }

 private:
  std::vector<File*> files_;
};

constexpr int kSizeBits = 32;

Bytes encodeStream(const Bytes& bytes, Part part, ByteView example = {}) {
  Bytes output;
  ArithmeticEncoder encoder(output);
  SymbolEncoder(encoder).codeEvenly(static_cast<std::uint32_t>(bytes.size()), kSizeBits);
  formatOf(part, example)->encode(bytes, encoder);
  encoder.finish();
  return output;
}

Bytes decodeStream(ByteView input, Part part, ByteView example = {}) {
  ArithmeticDecoder decoder(input);
  const std::size_t size = SymbolDecoder(decoder).codeEvenly(0, kSizeBits);
  return formatOf(part, example)->decode(decoder, size);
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

std::vector<TypeLibrary> readTypeLibraries(Package& package) {
  std::vector<TypeLibrary> libraries;
  for (const File* file : package.filesOf(Kind::kInterfaces))
    libraries.push_back(readTypeLibrary(file->contents).value());
  return libraries;
}

/// The libraries must have the right number, and for the ids, everything else.
void codeInterfaces(SymbolCoder& symbols, std::vector<TypeLibrary>& libraries) {
  InterfaceCoder coder(symbols);
  for (TypeLibrary& library : libraries) coder.code(library);
}

void codeIds(SymbolCoder& symbols, std::vector<TypeLibrary>& libraries, ByteView constants) {
  InterfaceIdCoder coder(symbols, constants);
  for (TypeLibrary& library : libraries) coder.code(library);
}

Bytes constantExamples(Package& package, const std::vector<CharsetTable>& tables) {
  Bytes examples = listWords(join(package.filesOf(Kind::kText)));
  const Bytes grids = reverseGrids(tables);
  examples.insert(examples.end(), grids.begin(), grids.end());
  return examples;
}

Bytes encodePart(Package& package, Part part) {
  switch (part) {
    case kTextPart: return TextStream(package).compress();
    case kOtherPart: return encodeStream(takeOther(package.filesOf(Kind::kOther)), part);
    case kOutlinePart:
    case kPixelPart: return encodePictures(package, part);
    case kInterfacePart:
      return encodeStage([&](SymbolCoder& symbols) {
        std::vector<TypeLibrary> libraries = readTypeLibraries(package);
        codeInterfaces(symbols, libraries);
      });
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
    case kIdPart:
      return encodeStage([&](SymbolCoder& symbols) {
        std::vector<TypeLibrary> libraries = readTypeLibraries(package);
        codeIds(symbols, libraries, objects.takeConstants());
      });
    case kNamePart:
      return encodeStream(objects.takeNames(), part, namesOfMethods(readTypeLibraries(package)));
    case kConstantPart: return encodeStream(constants, part, constantExamples(package, dataTables));
    case kDataPart:
      prepareData(data);
      return encodeStream(data, part, constants);
    case kCharsetPart:
      return encodeStage([&](SymbolCoder& symbols) {
        CharsetCoder coder(symbols);
        coder.code(constantTables);
        coder.code(dataTables);
      });
    case kSymbolPart: return encodeStage([&](SymbolCoder& coder) { objects.codeSymbols(coder); });
    case kCodePart: return encodeStage([&](SymbolCoder& coder) { objects.codeInstructions(coder); });
    default: return encodeStage([&](SymbolCoder& coder) { objects.codePointers(coder); });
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

  // What does not depend on each other is decoded at the same time.
  const auto start = [](auto task) { return std::async(std::launch::async, task); };
  auto pictures = start([&] { decodePictures(package, parts[kOutlinePart], parts[kPixelPart]); });
  auto others =
      start([&] { putOther(decodeStream(parts[kOtherPart], kOtherPart), package.filesOf(Kind::kOther)); });

  const auto interfaceFiles = package.filesOf(Kind::kInterfaces);
  std::vector<TypeLibrary> libraries(interfaceFiles.size());
  decodeStage(parts[kInterfacePart], [&](SymbolCoder& coder) { codeInterfaces(coder, libraries); });
  const Bytes methods = namesOfMethods(libraries);

  std::vector<CharsetTable> constantTables;
  std::vector<CharsetTable> dataTables;
  decodeStage(parts[kCharsetPart], [&](SymbolCoder& symbols) {
    CharsetCoder coder(symbols);
    coder.code(constantTables);
    coder.code(dataTables);
  });
  // The data model learns from the constants with their character tables
  // removed. The pointers need the complete constants, but can run while
  // the data is still being decoded. Share the compact form read-only.
  const auto compact =
      start([&] {
        TextStream(package).decompress(parts[kTextPart]);
        return decodeStream(parts[kConstantPart], kConstantPart, constantExamples(package, dataTables));
      }).share();
  auto rest = start([&] {
    Bytes data = decodeStream(parts[kDataPart], kDataPart, compact.get());
    restoreData(data);
    putCharsetTables(data, dataTables);
    return data;
  });

  const auto objectFiles = package.filesOf(Kind::kObject);
  ObjectCoder objects(objectFiles);
  // Both stages walk the same list of libraries. Start decoding the first library's
  // instructions while the symbol decoder continues with later libraries.
  std::vector<std::promise<void>> ready(objectFiles.size());
  std::vector<std::future<void>> tables;
  for (auto& signal : ready) tables.push_back(signal.get_future());
  auto namesAndSymbols = std::async(std::launch::async, [&, signals = std::move(ready)]() mutable {
    // Destroy pending promises even on error, so the code decoder never waits indefinitely.
    auto completed = std::move(signals);
    ArithmeticDecoder names(parts[kNamePart]);
    std::size_t left = SymbolDecoder(names).codeEvenly(0, kSizeBits);
    BlendedPredictor predictor(Stream<NameModel>{methods});
    for (std::uint8_t byte : methods) {
      for (int i = 7; i >= 0; --i) predictor.update((byte >> i) & 1);
    }
    const auto read = [&](std::span<std::uint8_t> section) {
      if (left < section.size()) throw std::runtime_error("missing Mozilla symbol names");
      left -= section.size();
      for (std::uint8_t& byte : section) {
        int value = 0;
        for (int i = 0; i < 8; ++i) {
          const int bit = names.decode(predictor.p1());
          predictor.update(bit);
          value = value * 2 + bit;
        }
        byte = static_cast<std::uint8_t>(value);
      }
    };
    decodeStage(parts[kSymbolPart], [&](SymbolCoder& coder) { objects.codeSymbols(coder, read, completed); });
    if (left != 0) throw std::runtime_error("extra Mozilla symbol names");
  });
  decodeStage(parts[kCodePart], [&](SymbolCoder& coder) { objects.codeInstructions(coder, tables); });
  namesAndSymbols.get();
  Bytes constants = compact.get();
  putCharsetTables(constants, constantTables);
  objects.putConstants(constants);
  decodeStage(parts[kPointerPart], [&](SymbolCoder& coder) { objects.codePointers(coder); });
  objects.putRest(rest.get());
  objects.moveTo(objectFiles);

  decodeStage(parts[kIdPart], [&](SymbolCoder& coder) { codeIds(coder, libraries, constants); });
  for (std::size_t i = 0; i < libraries.size(); ++i)
    interfaceFiles[i]->contents = writeTypeLibrary(libraries[i]);
  pictures.get();
  others.get();
  return pack(package);
}

}  // namespace silpack::mozilla
