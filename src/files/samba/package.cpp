#include "files/samba/package.h"

#include <algorithm>
#include <array>
#include <string>
#include <string_view>
#include <tuple>
#include <utility>

#include "core/input/tar.h"
#include "files/samba/header_list.h"

namespace silpack::samba {
namespace {

std::string_view asText(ByteView bytes) { return {reinterpret_cast<const char*>(bytes.data()), bytes.size()}; }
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

/// The list with the names of all characters comes first. The large code pages come last.
/// They can learn from each other, and this order suits them.
std::size_t placeInTables(const File& file) {
  constexpr std::array<std::string_view, 5> kPlaces = {"/UnicodeData-Latest.txt", "", "/CP950.TXT", "/CP936.TXT",
                                                       "/CP932.TXT"};
  if (file.name.ends_with("/CP949.TXT")) return kPlaces.size();
  for (std::size_t i = 0; i < kPlaces.size(); ++i) {
    if (!kPlaces[i].empty() && file.name.ends_with(kPlaces[i])) return i;
  }
  return 1;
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
  std::ranges::stable_sort(lists.tables, {}, placeInTables);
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
  if (files.tables.empty()) return std::nullopt;
  const CharacterNames names(asText(contentOf(files.tables[0])));
  for (const File& file : files.tables) package.tables.push_back(takeApart(contentOf(file), names));
  for (const File& file : files.gifs) {
    auto gif = unpackGif(contentOf(file));
    if (!gif) return std::nullopt;
    package.gifs.push_back(std::move(*gif));
  }
  planText(package);
  if (joinHeaders(splitHeaders(package.headers)) != package.headers) return std::nullopt;
  if (!std::ranges::equal(packUp(package, tar.size()), tar)) return std::nullopt;
  return package;
}

CharacterNames namesFor(const Package& package) {
  return CharacterNames(package.tables.empty() ? std::string_view{} : asText(package.tables[0].text));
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
  auto pdf = package.pdfs.begin();
  ByteView text = package.text;
  for (const File& file : files.text) {
    std::size_t used = file.size;
    if (isPdf(file)) {
      put(file, packPdf(*pdf));
      used = pdf->frame.size();
      for (const PdfStream& stream : pdf->streams) used += stream.content.size();
      ++pdf;
    } else {
      put(file, text.first(used));
    }
    text = text.subspan(used);
  }
  const CharacterNames names = namesFor(package);
  for (std::size_t i = 0; i < files.tables.size(); ++i) put(files.tables[i], putTogether(package.tables[i], names));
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
  package.tables.resize(files.tables.size());
  package.gifs.resize(files.gifs.size());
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
