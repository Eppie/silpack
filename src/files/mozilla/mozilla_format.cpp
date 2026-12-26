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
#include "files/mozilla/manifest_coder.h"
#include "files/mozilla/object_coder.h"
#include "files/mozilla/package.h"
#include "files/mozilla/text_model.h"

namespace silpack::mozilla {
namespace {

// The contents of all scripts, pages and so on, one after the other.
class TextStream final : public FileFormat {
 public:
  std::unique_ptr<FileModel> makeModel(const History& history) const override {
    return std::make_unique<TextModel>(history);
  }
};

// Everything is coded in parts, which can all be coded at the same time. This order is also the
// order in the output.
enum Part : std::size_t {
  kTextPart,
  kPicturePart,
  kOtherPart,
  // Programs and libraries. Each part needs those before it.
  kNamePart,
  kConstantPart,
  kSymbolPart,
  kCodePart,
  kPointerPart,
  kDataPart,
  kParts
};

const FileFormat& formatOf(Part part) {
  static const FileFormat kPlain;
  static const TextStream kText;
  return part == kTextPart ? static_cast<const FileFormat&>(kText) : kPlain;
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

Bytes encodeBytes(const Bytes& bytes, Part part) {
  Bytes output;
  ArithmeticEncoder encoder(output);
  SymbolEncoder(encoder).codeEvenly(static_cast<std::uint32_t>(bytes.size()), kSizeBits);
  formatOf(part).encode(bytes, encoder);
  encoder.finish();
  return output;
}

Bytes decodeBytes(ByteView input, Part part) {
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

Bytes encodePart(Package& package, Part part) {
  switch (part) {
    case kTextPart: return encodeBytes(join(package.filesOf(Kind::kText)), part);
    case kPicturePart: return encodeBytes(join(package.filesOf(Kind::kPicture)), part);
    case kOtherPart: return encodeBytes(join(package.filesOf(Kind::kOther)), part);
    default: break;
  }
  ObjectCoder objects(package.filesOf(Kind::kObject));
  objects.readLibraries();
  switch (part) {
    case kNamePart: return encodeBytes(objects.takeNames(), part);
    case kConstantPart: return encodeBytes(objects.takeConstants(), part);
    case kSymbolPart:
      return encodeStage([&](SymbolCoder& coder) {
        objects.codeSymbols(coder, objects.takeNames(), objects.takeConstants());
      });
    case kCodePart: return encodeStage([&](SymbolCoder& coder) { objects.codeInstructions(coder); });
    case kPointerPart: return encodeStage([&](SymbolCoder& coder) { objects.codePointers(coder); });
    default: return encodeBytes(objects.takeRest(), part);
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
                      [&, part, kind] { split(decodeBytes(parts[part], part), package.filesOf(kind)); });
  };
  auto text = restoreFiles(kTextPart, Kind::kText);
  auto pictures = restoreFiles(kPicturePart, Kind::kPicture);
  auto others = restoreFiles(kOtherPart, Kind::kOther);

  const auto objectFiles = package.filesOf(Kind::kObject);
  ObjectCoder objects(objectFiles);
  auto names = std::async(std::launch::async, [&] { return decodeBytes(parts[kNamePart], kNamePart); });
  const Bytes constants = decodeBytes(parts[kConstantPart], kConstantPart);
  decodeStage(parts[kSymbolPart],
              [&](SymbolCoder& coder) { objects.codeSymbols(coder, names.get(), constants); });
  decodeStage(parts[kCodePart], [&](SymbolCoder& coder) { objects.codeInstructions(coder); });
  decodeStage(parts[kPointerPart], [&](SymbolCoder& coder) { objects.codePointers(coder); });
  objects.putRest(decodeBytes(parts[kDataPart], kDataPart));
  objects.moveTo(objectFiles);
  text.get();
  pictures.get();
  others.get();
  return pack(package);
}

}  // namespace silpack::mozilla
