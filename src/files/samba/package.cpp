#include "files/samba/package.h"

#include <algorithm>
#include <string>
#include <string_view>
#include <tuple>
#include <utility>

#include "core/input/tar.h"

namespace silpack::samba {
namespace {

void append(Bytes& bytes, ByteView more) { bytes.insert(bytes.end(), more.begin(), more.end()); }

struct File {
  ByteView header;
  std::string_view name;
  std::size_t size = 0;   // of the content
  std::size_t place = 0;  // among all files in the tar
};

bool contains(std::string_view text, std::string_view part) { return text.find(part) != std::string_view::npos; }

bool isTable(const File& file) {
  return contains(file.name, "/codepages/") || contains(file.name, "/unicode_map");
}
bool isPdf(const File& file) { return file.name.ends_with(".pdf"); }
bool isGif(const File& file) { return file.name.ends_with(".gif"); }

/// Where in the text a file belongs. The manuals come first. Those that are there in several
/// versions have similar names, so they are sorted by name; the version that is easiest to
/// learn from comes first.
std::tuple<int, std::string> placeInText(const File& file) {
  const TextKind kind = textKindOf(file.name);
  if (contains(file.name, "/dbsgml/")) return {0, ""};
  if (contains(file.name, "/using_samba/")) return {1, ""};
  if (file.name.ends_with("/kurs.tex")) return {2, ""};
  if (file.name.ends_with("/kurs.pdf")) return {3, ""};
  if (isPdf(file)) return {5, ""};
  if (kind == TextKind::kCode) return {contains(file.name, "/include/") ? 8 : 7, ""};
  if (kind == TextKind::kScript && !contains(file.name, "/docs/")) return {6, ""};
  std::string name(file.name.substr(file.name.rfind('/') + 1));
  name.resize(std::min(name.find('.'), name.size()));
  for (char& c : name) {
    if (c >= 'A' && c <= 'Z') c = static_cast<char>(c | 0x20);
  }
  return {4, std::move(name)};
}

struct FileLists {
  std::vector<File> text, tables, gifs;
};

FileLists sortFiles(ByteView headers) {
  FileLists lists;
  for (std::size_t place = 0; place * kTarBlock < headers.size(); ++place) {
    const ByteView header = headers.subspan(place * kTarBlock, kTarBlock);
    const std::string_view field(reinterpret_cast<const char*>(header.data()), kTarNameLength);
    const File file{header, field.substr(0, field.find('\0')), tarContentSize(header), place};
    (isGif(file) ? lists.gifs : isTable(file) ? lists.tables : lists.text).push_back(file);
  }
  std::ranges::stable_sort(lists.text, {}, placeInText);
  return lists;
}

std::size_t blocksFor(std::size_t size) { return (size + kTarBlock - 1) / kTarBlock; }

}  // namespace

std::optional<Package> unpack(ByteView tar) {
  constexpr std::string_view kFirstName = "samba-2.2.3a/";
  if (!std::ranges::equal(tar.first(std::min(tar.size(), kFirstName.size())), kFirstName)) return std::nullopt;
  const auto archive = parseTar(tar);
  if (!archive) return std::nullopt;

  Package package;
  for (const TarMember& member : archive->members) append(package.headers, member.bytes.first(kTarBlock));
  const FileLists files = sortFiles(package.headers);
  const auto contentOf = [&](const File& file) {
    return archive->members[file.place].bytes.subspan(kTarBlock, file.size);
  };
  for (const File& file : files.text) {
    if (!isPdf(file)) {
      append(package.text, contentOf(file));
      continue;
    }
    const Pdf& pdf = package.pdfs.emplace_back(unpackPdf(contentOf(file)));
    append(package.text, pdf.frame);
    for (const PdfStream& stream : pdf.streams) append(package.text, stream.content);
  }
  for (const File& file : files.tables) append(package.tables, contentOf(file));
  for (const File& file : files.gifs) {
    auto gif = unpackGif(contentOf(file));
    if (!gif) return std::nullopt;
    append(package.frames, gif->frame);
    package.gifs.push_back(std::move(*gif));
  }
  planText(package);
  if (!std::ranges::equal(packUp(package, tar.size()), tar)) return std::nullopt;
  return package;
}

Bytes packUp(const Package& package, std::size_t size) {
  const std::size_t count = package.headers.size() / kTarBlock;
  const FileLists files = sortFiles(package.headers);
  std::vector<std::size_t> starts(count + 1);
  for (const auto* list : {&files.text, &files.tables, &files.gifs}) {
    for (const File& file : *list) starts[file.place + 1] = (1 + blocksFor(file.size)) * kTarBlock;
  }
  for (std::size_t i = 0; i < count; ++i) starts[i + 1] += starts[i];

  Bytes tar(size);  // zero wherever there is nothing else
  const auto put = [&](const File& file, ByteView content) {
    const auto start = tar.begin() + static_cast<std::ptrdiff_t>(starts[file.place]);
    std::ranges::copy(content.first(std::min(content.size(), file.size)), std::ranges::copy(file.header, start).out);
  };
  const auto putAll = [&](const std::vector<File>& list, ByteView contents) {
    auto pdf = package.pdfs.begin();
    for (const File& file : list) {
      std::size_t used = file.size;
      if (isPdf(file)) {
        put(file, packPdf(*pdf));
        used = pdf->frame.size();
        for (const PdfStream& stream : pdf->streams) used += stream.content.size();
        ++pdf;
      } else {
        put(file, contents.first(used));
      }
      contents = contents.subspan(used);
    }
  };
  putAll(files.text, package.text);
  putAll(files.tables, package.tables);
  for (std::size_t i = 0; i < files.gifs.size(); ++i) put(files.gifs[i], packGif(package.gifs[i]));
  return tar;
}

void planText(Package& package) {
  const FileLists files = sortFiles(package.headers);
  std::size_t end = 0;
  const auto add = [&](std::size_t size, TextKind kind) {
    end += size;
    if (size > 0) package.sections.push_back({end, kind});
  };
  auto pdf = package.pdfs.begin();
  for (const File& file : files.text) {
    if (!isPdf(file)) {
      add(file.size, textKindOf(file.name));
      continue;
    }
    add(pdf->frame.size(), TextKind::kPdfFrame);
    for (const PdfStream& stream : pdf->streams) add(stream.content.size(), TextKind::kPdfPage);
    ++pdf;
  }
  package.text.resize(end);
  std::size_t tables = 0;
  for (const File& file : files.tables) tables += file.size;
  package.tables.resize(tables);
}

void readFrames(Package& package) {
  for (ByteView left = package.frames; !left.empty(); left = left.subspan(package.gifs.back().frame.size())) {
    package.gifs.push_back(readGifFrame(left).value());
  }
}

void readPdfs(Package& package) {
  std::size_t section = 0;
  const auto read = [&](Bytes& part) {
    if (part.empty()) return;
    const std::size_t start = package.sections[section++].end - part.size();
    std::copy_n(package.text.begin() + static_cast<std::ptrdiff_t>(start), part.size(), part.begin());
  };
  for (Pdf& pdf : package.pdfs) {
    while (package.sections[section].kind != TextKind::kPdfFrame) ++section;
    read(pdf.frame);
    for (PdfStream& stream : pdf.streams) read(stream.content);
  }
}

}  // namespace silpack::samba
