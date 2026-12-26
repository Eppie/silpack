#include "files/samba/package.h"

#include <algorithm>
#include <string_view>
#include <utility>

#include "core/input/tar.h"

namespace silpack::samba {
namespace {

void append(Bytes& bytes, ByteView more) { bytes.insert(bytes.end(), more.begin(), more.end()); }

enum class Kind { kPlain, kPdf, kGif };

struct File {
  ByteView header;
  std::size_t size = 0;   // of the content
  std::size_t place = 0;  // among all files in the tar
  Kind kind = Kind::kPlain;
};

Kind kindOf(ByteView header) {
  std::string_view name(reinterpret_cast<const char*>(header.data()), kTarNameLength);
  name = name.substr(0, name.find('\0'));
  return name.ends_with(".gif") ? Kind::kGif : name.ends_with(".pdf") ? Kind::kPdf : Kind::kPlain;
}

/// The files in the order in which their contents are in the text.
std::vector<File> filesInTextOrder(ByteView headers) {
  std::vector<File> files;
  for (std::size_t place = 0; place * kTarBlock < headers.size(); ++place) {
    const ByteView header = headers.subspan(place * kTarBlock, kTarBlock);
    files.push_back({header, tarContentSize(header), place, kindOf(header)});
  }
  std::ranges::stable_sort(files, {}, &File::kind);
  return files;
}

std::size_t blocksFor(std::size_t size) { return (size + kTarBlock - 1) / kTarBlock; }

}  // namespace

std::optional<Package> unpack(ByteView tar) {
  constexpr std::string_view kFirstName = "samba-2.2.3a/";
  if (!std::ranges::equal(tar.first(std::min(tar.size(), kFirstName.size())), kFirstName)) return std::nullopt;
  const auto archive = parseTar(tar);
  if (!archive) return std::nullopt;

  Package package;
  package.files = archive->members.size();
  for (const TarMember& member : archive->members) append(package.text, member.bytes.first(kTarBlock));
  const Bytes headers = package.text;
  for (const File& file : filesInTextOrder(headers)) {
    const ByteView content = archive->members[file.place].bytes.subspan(kTarBlock, file.size);
    switch (file.kind) {
      case Kind::kPlain: append(package.text, content); break;
      case Kind::kPdf: {
        const Pdf& pdf = package.pdfs.emplace_back(unpackPdf(content));
        append(package.text, pdf.frame);
        for (const PdfStream& stream : pdf.streams) append(package.text, stream.content);
        break;
      }
      case Kind::kGif: {
        auto gif = unpackGif(content);
        if (!gif) return std::nullopt;
        append(package.text, gif->frame);
        package.gifs.push_back(std::move(*gif));
        break;
      }
    }
  }
  if (!std::ranges::equal(packUp(package, tar.size()), tar)) return std::nullopt;
  return package;
}

Bytes packUp(const Package& package, std::size_t size) {
  const ByteView text = package.text;
  const std::size_t headersSize = package.files * kTarBlock;
  const std::vector<File> files = filesInTextOrder(text.first(headersSize));

  std::vector<std::size_t> starts(package.files + 1);
  for (const File& file : files) starts[file.place + 1] = (1 + blocksFor(file.size)) * kTarBlock;
  for (std::size_t i = 0; i < package.files; ++i) starts[i + 1] += starts[i];

  Bytes tar(size);  // zero wherever there is nothing else
  const auto put = [&](std::size_t start, ByteView content) {
    std::ranges::copy(content.first(std::min(content.size(), size - start)),
                      tar.begin() + static_cast<std::ptrdiff_t>(start));
  };
  std::size_t position = headersSize;
  auto pdf = package.pdfs.begin();
  auto gif = package.gifs.begin();
  for (const File& file : files) {
    put(starts[file.place], file.header);
    const std::size_t start = starts[file.place] + kTarBlock;
    switch (file.kind) {
      case Kind::kPlain:
        put(start, text.subspan(position, file.size));
        position += file.size;
        break;
      case Kind::kPdf: put(start, packPdf(*pdf++)); break;
      case Kind::kGif: put(start, packGif(*gif++)); break;
    }
  }
  return tar;
}

void readText(Package& package) {
  const ByteView text = package.text;
  std::size_t position = package.files * kTarBlock;
  const auto take = [&](Bytes& part) {
    const ByteView bytes = text.subspan(position, part.size());
    std::ranges::copy(bytes, part.begin());
    position += part.size();
  };
  auto pdf = package.pdfs.begin();
  for (const File& file : filesInTextOrder(text.first(position))) {
    switch (file.kind) {
      case Kind::kPlain: position += file.size; break;
      case Kind::kPdf:
        take(pdf->frame);
        for (PdfStream& stream : pdf->streams) take(stream.content);
        ++pdf;
        break;
      case Kind::kGif:
        package.gifs.push_back(readGifFrame(text.subspan(position)).value());
        position += package.gifs.back().frame.size();
        break;
    }
  }
}

}  // namespace silpack::samba
