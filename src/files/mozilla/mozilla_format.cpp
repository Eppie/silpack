#include "files/all_formats.h"

#include <algorithm>
#include <array>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string_view>
#include <utility>
#include <vector>

#include "core/coding/byte_stream.h"
#include "core/model/context_mixing_predictor.h"
#include "core/parallel.h"
#include "core/progress.h"
#include "core/symbols/symbol_coder.h"
#include "core/text/token_stream.h"
#include "files/mozilla/binary_model.h"
#include "files/mozilla/charset_tables.h"
#include "files/mozilla/gif.h"
#include "files/mozilla/glyph_tables.h"
#include "files/mozilla/interface_coder.h"
#include "files/mozilla/manifest_coder.h"
#include "files/mozilla/name_model.h"
#include "files/mozilla/name_order.h"
#include "files/mozilla/object_coder.h"
#include "files/mozilla/mozilla_package.h"
#include "files/mozilla/palette_pixel_coder.h"
#include "files/mozilla/png.h"
#include "files/mozilla/mozilla_text_model.h"
#include "files/mozilla/training_examples.h"
#include "files/mozilla/type_library.h"

namespace silpack::mozilla {
namespace {

// Adds nothing to the shared model, but takes a lot less memory. That is enough for a few megabytes.
class SmallModel final : public FileModel {
 public:
  using FileModel::FileModel;
  int tableBits() const override { return 18; }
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

ModelFactory modelFor(Part part) {
  switch (part) {
    case kNamePart: return makeModel<NameModel>;
    case kConstantPart:
    case kDataPart: return makeModel<BinaryModel>;
    default: return makeModel<SmallModel>;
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
      if (stream.front() > 1) throw std::runtime_error("invalid PNG flag");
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
  if (!stream.empty()) throw std::runtime_error("extra Mozilla file data");
}

// The manifest tells us where each file ends, and whether to expect code or markup.
ModelFactory textModel(const std::vector<File*>& files) {
  return [&files](const History& history) { return std::make_unique<MozillaTextModel>(history, files); };
}

Bytes encodeText(MozillaPackage& package) {
  const auto files = package.filesOf(Kind::kText);
  Bytes output;
  ArithmeticEncoder encoder(output);
  auto bytes = join(files);
  text::codeTokens(bytes, textModel(files), MozillaTextModel::sections(files), encoder);
  encoder.finish();
  return output;
}

void decodeText(MozillaPackage& package, ArithmeticDecoder& decoder) {
  const auto files = package.filesOf(Kind::kText);
  std::size_t size = 0;
  for (const File* file : files) size += file->contents.size();
  decoder.checkedSize(size);
  Bytes bytes(size);
  text::codeTokens(bytes, textModel(files), MozillaTextModel::sections(files), decoder);
  split(bytes, files);
}

constexpr int kSizeBits = 32;

Bytes encodeStream(const Bytes& bytes, Part part, ByteView example = {}) {
  Bytes output;
  ArithmeticEncoder encoder(output);
  SymbolEncoder(encoder).codeEvenly(static_cast<std::uint32_t>(bytes.size()), kSizeBits);
  if (part == kNamePart) {
    SymbolEncoder writer(encoder);
    progress::Stream progress(bytes.size());
    ContextMixingPredictor predictor(makeModel<NameModel>, example);
    NameOrder order;
    for (const auto byte : bytes) {
      order.code(writer, predictor, byte);
      progress.advance();
    }
  } else {
    encodeBytes(bytes, encoder, modelFor(part), example);
  }
  encoder.finish();
  return output;
}

Bytes decodeStream(ArithmeticDecoder& decoder, Part part, ByteView example = {}) {
  const std::size_t size = SymbolDecoder(decoder).codeEvenly(0, kSizeBits);
  return decodeBytes(decoder, size, modelFor(part), example);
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
void decodeStage(ArithmeticDecoder& decoder, Stage stage) {
  SymbolDecoder symbols(decoder);
  stage(symbols);
}

Bytes encodePictures(MozillaPackage& package, Part part) {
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
    PalettePixelCoder coder(symbols);
    for (Gif& picture : pictures) {
      for (GifFrame& frame : picture.frames) coder.code(frame);
    }
  });
}

void decodePictures(MozillaPackage& package, ArithmeticDecoder& outlinePart, ArithmeticDecoder& pixelPart) {
  const Bytes outlines = decodeStream(outlinePart, kOutlinePart);
  decodeStage(pixelPart, [&](SymbolCoder& symbols) {
    PalettePixelCoder coder(symbols);
    ByteView rest = outlines;
    for (File* file : package.filesOf(Kind::kPicture)) {
      Gif picture = readOutline(rest);
      for (GifFrame& frame : picture.frames) coder.code(frame);
      file->contents = packGif(picture);
    }
    if (!rest.empty()) throw std::runtime_error("extra GIF outlines");
  });
}

std::vector<TypeLibrary> readTypeLibraries(MozillaPackage& package) {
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

Bytes constantExamples(MozillaPackage& package, const std::vector<CharsetTable>& tables) {
  Bytes examples = listWords(join(package.filesOf(Kind::kText)));
  const Bytes grids = reverseGrids(tables);
  examples.insert(examples.end(), grids.begin(), grids.end());
  return examples;
}

Bytes encodePart(MozillaPackage& package, Part part) {
  switch (part) {
    case kTextPart: return encodeText(package);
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
      glyphs::pack(data);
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

bool matches(ByteView input) {
  constexpr std::string_view kFirstName = "mozilla/";
  return input.size() > kFirstName.size() && std::equal(kFirstName.begin(), kFirstName.end(), input.begin());
}

// First comes one bit that says whether the input could be taken apart.
bool tryEncode(ByteView input, ArithmeticEncoder& encoder) {
  if (!matches(input)) return false;
  SymbolEncoder symbols(encoder);
  std::optional<MozillaPackage> package = unpack(input);
  symbols.codeEvenly(package.has_value(), 1);
  if (!package) {
    encodeBytes(input, encoder);
    return true;
  }

  std::array<Bytes, kParts> parts;
  parallelFor(kParts, [&](std::size_t i) { parts[i] = encodePart(*package, static_cast<Part>(i)); });
  ManifestCoder(symbols).code(*package, input.size());
  for (const auto& part : parts) symbols.writeStream(part);
  return true;
}

Bytes decode(ArithmeticDecoder& decoder, std::size_t size) {
  SymbolDecoder symbols(decoder);
  if (symbols.codeEvenly(0, 1) == 0) return decodeBytes(decoder, size);

  MozillaPackage package;
  ManifestCoder(symbols).code(package, size);
  // Each part has its own arithmetic register. Keep the backing bytes alive
  // until the last worker has joined and all terminators have been checked.
  std::array<Bytes, kParts> storage;
  std::vector<ArithmeticDecoder> parts;
  parts.reserve(kParts);
  for (auto& stream : storage) {
    stream = symbols.readStream();
    parts.emplace_back(stream, decoder.limit());
  }
  decoder.finish();

  // What does not depend on each other is decoded at the same time.
  auto pictures = startTask([&] { decodePictures(package, parts[kOutlinePart], parts[kPixelPart]); });
  auto others = startTask(
      [&] { putOther(decodeStream(parts[kOtherPart], kOtherPart), package.filesOf(Kind::kOther)); });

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
      startTask([&] {
        decodeText(package, parts[kTextPart]);
        return decodeStream(parts[kConstantPart], kConstantPart, constantExamples(package, dataTables));
      }).share();
  auto rest = startTask([&] {
    Bytes data = decodeStream(parts[kDataPart], kDataPart, compact.get());
    glyphs::restore(data);
    restoreData(data);
    putCharsetTables(data, dataTables);
    return data;
  });

  const auto objectFiles = package.filesOf(Kind::kObject);
  ObjectCoder objects(objectFiles);
  // Both stages walk the same list of libraries. Start decoding the first library's
  // instructions while the symbol decoder continues with later libraries.
  const auto namesAndSymbols = [&](auto& completed) {
    auto& names = parts[kNamePart];
    SymbolDecoder reader(names);
    NameOrder order;
    std::size_t left = names.checkedSize(reader.codeEvenly(0, kSizeBits));
    progress::Stream progress(left);
    ContextMixingPredictor predictor(makeModel<NameModel>, methods);
    const auto read = [&](std::span<std::uint8_t> section) {
      if (left < section.size()) throw std::runtime_error("missing Mozilla symbol names");
      left -= section.size();
      for (auto& byte : section) byte = order.code(reader, predictor, 0);
      progress.advance(section.size());
    };
    decodeStage(parts[kSymbolPart], [&](SymbolCoder& coder) { objects.codeSymbols(coder, read, completed); });
    if (left != 0) throw std::runtime_error("extra Mozilla symbol names");
  };
  pipeline(objectFiles.size(), namesAndSymbols, [&](auto& tables) {
    decodeStage(parts[kCodePart], [&](SymbolCoder& coder) { objects.codeInstructions(coder, tables); });
  });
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
  for (const auto& part : parts) part.finish();
  return pack(package);
}

}  // namespace

// The Silesia file `mozilla`: a tar of the web browser Mozilla 1.0 for Tru64 UNIX.
const FileFormat kFormat{tryEncode, decode};

}  // namespace silpack::mozilla
