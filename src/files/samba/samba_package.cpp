#include "files/samba/samba_package.h"

#include <algorithm>
#include <array>
#include <initializer_list>
#include <map>
#include <stdexcept>
#include <string>
#include <string_view>
#include <tuple>
#include <utility>

#include "core/fail.h"
#include "core/input/tar.h"
#include "core/sort.h"
#include "files/samba/configure.h"
#include "files/samba/header_list.h"
#include "files/samba/manual.h"

namespace silpack::samba {
namespace {

void append(Bytes& bytes, ByteView more) { bytes.insert(bytes.end(), more.begin(), more.end()); }

struct File {
  ByteView header;
  std::string_view name;
  std::size_t size = 0;    // of the content
  std::size_t offset = 0;  // of the header in the tar
};

bool contains(std::string_view text, std::string_view part) {
  return text.find(part) != std::string_view::npos;
}

bool isTable(const File& file) {
  return contains(file.name, "/codepages/") || contains(file.name, "/unicode_map");
}
bool isPdf(const File& file) { return file.name.ends_with(".pdf"); }
bool isGif(const File& file) { return file.name.ends_with(".gif"); }

bool isConfigure(const File& file) { return file.name.ends_with("/configure"); }
bool isPatch(const File& file) { return file.name.ends_with("/configure.patch"); }
bool rewritten(const File& file) {
  return Manuals::isPage(file.name) || file.name.ends_with("proto.h") || isConfigure(file) || isPatch(file);
}

// A generated header lists the public functions of a number of C files.
// Read the declarations as the generator did, adding the semicolons. If
// the whole list for a file is right, one marker can stand for it.
class GeneratedFiles {
 public:
  void read(const File& file, ByteView bytes) {
    manuals_.read(file.name, asText(bytes));
    constexpr std::string_view source = "/source/";
    const auto base = file.name.find(source);
    if (base == std::string_view::npos || !file.name.ends_with(".c")) return;
    std::string& list = files_[file.name.substr(base + source.size())];
    std::string_view text = asText(bytes);
    bool continued = false;
    while (!text.empty()) {
      const auto end = text.find('\n');
      if (end == std::string_view::npos) break;
      const auto line = text.substr(0, end);
      text.remove_prefix(end + 1);
      if (!continued) {
        if (line.empty() || line.starts_with("static") || line.starts_with("extern") ||
            line.starts_with("typedef") || line.find(';') != std::string_view::npos)
          continue;
        const auto first = static_cast<char>(line.front() | 32);
        const auto open = line.find('(');
        if (first < 'a' || first > 'z' || open == std::string_view::npos ||
            !looksLikeDeclaration(line.substr(0, open)))
          continue;
      }
      const auto last = line.find_last_not_of(" \t");
      continued = last == std::string_view::npos || line[last] != ')';
      list += line;
      list += continued ? "\n" : ";\n";
    }
  }

  Bytes rewrite(const File& file, ByteView contents, bool restore) {
    if (Manuals::isPage(file.name)) return manuals_.page(file.name, contents, file.size, restore);
    if (isConfigure(file)) return configure_.script(asText(contents), restore);
    if (isPatch(file)) return configure_.patch(asText(contents), restore);
    constexpr std::string_view prefix = "/*The following definitions come from  ";
    constexpr std::string_view suffix = "  */\n\n";
    constexpr char marker = 1;
    const auto text = asText(contents);
    Bytes result;
    std::size_t done = 0;
    for (std::size_t start = 0; start < text.size();) {
      const auto comment = text.find(prefix, start);
      if (comment == std::string_view::npos) break;
      const auto name = comment + prefix.size();
      const auto end = text.find(suffix, name);
      if (end == std::string_view::npos) break;
      start = end + suffix.size();
      const auto it = files_.find(text.substr(name, end - name));
      if (it == files_.end() || it->second.empty()) continue;
      const auto& list = it->second;
      const auto tail = text.substr(start);
      append(result, contents.subspan(done, start - done));
      if (tail.starts_with(marker)) {
        if (restore) {
          if (tail.size() > 1 && tail[1] == 0) {
            if (result.size() > file.size || list.size() > file.size - result.size())
              fail("oversized generated Samba header");
            result.insert(result.end(), list.begin(), list.end());
            start += 2;
          } else {
            ++start;
          }
        } else {
          result.push_back(marker);
        }
      } else if (!restore && tail.starts_with(list)) {
        result.push_back(marker);
        result.push_back(0);
        start += list.size();
      }
      done = start;
    }
    append(result, contents.subspan(done));
    return result;
  }

 private:
  // Keep ordinary type names and pointer returns. Most other lines with
  // parentheses and no indentation are part of long comments.
  static bool looksLikeDeclaration(std::string_view line) {
    constexpr std::string_view gap = " \t*";
    while (line.starts_with("const ") || line.starts_with("struct ") || line.starts_with("enum ") ||
           line.starts_with("unsigned ") || line.starts_with("signed ") || line.starts_with("long ")) {
      line.remove_prefix(line.find(' ') + 1);
    }
    const auto name = line.find_first_not_of(gap, line.find_first_of(gap));
    if (name == std::string_view::npos) return false;
    line.remove_prefix(name);
    const auto end = line.find_first_of(gap);
    return end == std::string_view::npos || line.find_first_not_of(gap, end) == std::string_view::npos;
  }

  Manuals manuals_;
  Configure configure_;
  std::map<std::string_view, std::string> files_;
};

text::TextKind textKindOf(std::string_view fileName) {
  const std::string_view name = fileName.substr(fileName.rfind('/') + 1);
  const auto endsWith = [&](std::initializer_list<std::string_view> endings) {
    for (const std::string_view ending : endings) {
      if (name.ends_with(ending)) return true;
    }
    return false;
  };
  if (endsWith({".c", ".h", ".idl", ".struct", ".y", ".awk", ".pl", ".exp"})) return text::TextKind::kCode;
  if (endsWith({".html", ".sgml", ".dtd", ".mod", ".ent", ".dcl", ".dsl"})) return text::TextKind::kMarkup;
  if (endsWith({".1", ".5", ".7", ".8"})) return text::TextKind::kManual;
  if (endsWith({".tex"})) return text::TextKind::kTex;
  if (endsWith({".txt", ".doc"})) return text::TextKind::kPlain;
  if (fileName.find("docs/") != std::string_view::npos && name.find('.') == std::string_view::npos)
    return text::TextKind::kPlain;
  return text::TextKind::kScript;
}

/// Where in the text a file belongs. The manuals come first. Those that are there in several
/// versions have similar names, so they are sorted by name; the version that is easiest to
/// learn from comes first.
std::tuple<int, std::string> placeInText(const File& file) {
  const text::TextKind kind = textKindOf(file.name);
  if (contains(file.name, "/dbsgml/")) return {0, ""};
  if (contains(file.name, "/using_samba/")) return {1, ""};
  if (file.name.ends_with("/kurs.tex")) return {2, ""};
  if (file.name.ends_with("/kurs.pdf")) return {3, ""};
  if (isPdf(file)) return {5, ""};
  if (kind == text::TextKind::kCode) return {contains(file.name, "/include/") ? 8 : 7, ""};
  if (isPatch(file)) return {6, "patch"};  // after the script it describes
  if (kind == text::TextKind::kScript && !contains(file.name, "/docs/")) return {6, ""};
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
  constexpr std::array<std::string_view, 5> kPlaces = {"/UnicodeData-Latest.txt", "", "/CP950.TXT",
                                                       "/CP936.TXT", "/CP932.TXT"};
  if (file.name.ends_with("/CP949.TXT")) return kPlaces.size();
  for (std::size_t i = 0; i < kPlaces.size(); ++i) {
    if (!kPlaces[i].empty() && file.name.ends_with(kPlaces[i])) return i;
  }
  return 1;
}

struct FileLists {
  Array<File> text, tables, gifs;
};

// Establish the complete tar layout before allocating the text or writing any member.
FileLists sortFiles(ByteView headers, std::size_t tarSize) {
  if (headers.empty() || headers.size() % kTarBlock != 0 || headers.size() > tarSize)
    fail("invalid Samba tar headers");
  FileLists lists;
  std::size_t offset = 0;
  for (; !headers.empty(); headers = headers.subspan(kTarBlock)) {
    const ByteView header = headers.first(kTarBlock);
    const File file{header, tarNameField(header), tarContentSize(header), offset};
    const std::size_t dataBlocks = file.size / kTarBlock + (file.size % kTarBlock != 0);
    if (file.name.empty() || dataBlocks >= (tarSize - offset) / kTarBlock)
      fail("invalid Samba tar member");
    offset += (dataBlocks + 1) * kTarBlock;
    (isGif(file) ? lists.gifs : isTable(file) ? lists.tables : lists.text).push_back(file);
  }
  stableSort(lists.text, {}, placeInText);
  stableSort(lists.tables, {}, placeInTables);
  return lists;
}

void checkTextCounts(const FileLists& files, const SambaPackage& package) {
  if (!std::cmp_equal(std::ranges::count_if(files.text, isPdf), package.pdfs.size()) ||
      !std::cmp_equal(std::ranges::count_if(files.text, rewritten), package.rewrittenSizes.size()))
    fail("inconsistent Samba text file counts");
}

// An unrecognized input may restore to a different member size. Decline the
// format during detection, but report the error when reading a coded package.
std::optional<Bytes> assemble(const SambaPackage& package, std::size_t size);

}  // namespace

std::optional<SambaPackage> unpack(ByteView tar) {
  constexpr std::string_view kFirstName = "samba-2.2.3a/";
  if (!std::ranges::equal(tar.first(std::min(tar.size(), kFirstName.size())), kFirstName))
    return std::nullopt;
  const auto archive = parseTar(tar);
  if (!archive || archive->members.empty()) return std::nullopt;

  SambaPackage package;
  for (const TarMember& member : archive->members) append(package.headers, member.bytes.first(kTarBlock));
  const FileLists files = sortFiles(package.headers, tar.size());
  const auto contentOf = [&](const File& file) { return tar.subspan(file.offset + kTarBlock, file.size); };
  GeneratedFiles generated;
  for (const File& file : files.text) {
    if (rewritten(file)) {
      if (isPdf(file)) return std::nullopt;  // ambiguous member of docs/manpages/
      const Bytes shorter = generated.rewrite(file, contentOf(file), false);
      package.rewrittenSizes.push_back(shorter.size());
      append(package.text, shorter);
      continue;
    }
    if (!isPdf(file)) {
      generated.read(file, contentOf(file));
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
#if defined(__cpp_exceptions)
  try {
#endif
    planText(package, tar.size(), package.text.size());
    if (joinHeaders(splitHeaders(package.headers)) != package.headers) return std::nullopt;
    const auto restored = assemble(package, tar.size());
    if (!restored || !std::ranges::equal(*restored, tar)) return std::nullopt;
#if defined(__cpp_exceptions)
  } catch (const std::runtime_error&) {
    // A tar outside this format's conventions can still use the generic codec.
    return std::nullopt;
  }
#endif
  return package;
}

CharacterNames namesFor(const SambaPackage& package) {
  return CharacterNames(package.tables.empty() ? std::string_view{} : asText(package.tables[0].text));
}

namespace {

std::optional<Bytes> assemble(const SambaPackage& package, std::size_t size) {
  const FileLists files = sortFiles(package.headers, size);
  checkTextCounts(files, package);
  if (package.tables.size() != files.tables.size() || package.gifs.size() != files.gifs.size())
    fail("inconsistent Samba table or image count");

  Bytes tar(size);  // zero wherever there is nothing else
  const auto put = [&](const File& file, ByteView content) {
    if (content.size() != file.size) return false;
    const auto start = tar.begin() + static_cast<std::ptrdiff_t>(file.offset);
    std::ranges::copy(content, std::ranges::copy(file.header, start).out);
    return true;
  };
  auto pdf = package.pdfs.begin();
  ByteView text = package.text;
  const auto take = [&](std::size_t count) {
    if (count > text.size()) fail("truncated Samba text");
    const auto contents = text.first(count);
    text = text.subspan(count);
    return contents;
  };
  GeneratedFiles generated;
  auto rewrittenSize = package.rewrittenSizes.begin();
  for (const File& file : files.text) {
    if (isPdf(file)) {
      take(pdf->frame.size());
      for (const PdfStream& stream : pdf->streams) take(stream.content.size());
      if (!put(file, packPdf(*pdf))) return std::nullopt;
      ++pdf;
    } else if (rewritten(file)) {
      if (!put(file, generated.rewrite(file, take(*rewrittenSize++), true))) return std::nullopt;
    } else {
      const auto contents = take(file.size);
      generated.read(file, contents);
      if (!put(file, contents)) return std::nullopt;
    }
  }
  if (!text.empty()) fail("extra Samba text");
  const CharacterNames names = namesFor(package);
  for (std::size_t i = 0; i < files.tables.size(); ++i)
    if (!put(files.tables[i], putTogether(package.tables[i], names))) return std::nullopt;
  for (std::size_t i = 0; i < files.gifs.size(); ++i)
    if (!put(files.gifs[i], packGif(package.gifs[i]))) return std::nullopt;
  return tar;
}

}  // namespace

Bytes packUp(const SambaPackage& package, std::size_t size) {
  auto tar = assemble(package, size);
  if (!tar) fail("wrong Samba file size");
  return std::move(*tar);
}

void planText(SambaPackage& package, std::size_t tarSize, std::size_t maxExpandedBytes) {
  const FileLists files = sortFiles(package.headers, tarSize);
  checkTextCounts(files, package);
  package.sections.clear();
  std::size_t end = 0;
  const auto add = [&](std::size_t size, text::TextKind kind) {
    if (size > maxExpandedBytes - end) fail("Samba text exceeds expansion limit");
    end += size;
    if (size > 0) package.sections.push_back({end, kind});
  };
  auto pdf = package.pdfs.begin();
  auto rewrittenSize = package.rewrittenSizes.begin();
  for (const File& file : files.text) {
    if (!isPdf(file)) {
      add(rewritten(file) ? *rewrittenSize++ : file.size, textKindOf(file.name));
      continue;
    }
    add(pdf->frame.size(), text::TextKind::kPdfFrame);
    for (const PdfStream& stream : pdf->streams) add(stream.content.size(), text::TextKind::kPdfPage);
    ++pdf;
  }
  package.text.resize(end);
  package.tables.resize(files.tables.size());
  package.gifs.resize(files.gifs.size());
}

void readPdfs(SambaPackage& package) {
  std::size_t section = 0;
  const auto read = [&](Bytes& part, text::TextKind kind) {
    if (part.empty()) return;
    if (section == package.sections.size() || package.sections[section].kind != kind)
      fail("missing Samba PDF section");
    const std::size_t start = section == 0 ? 0 : package.sections[section - 1].end;
    const std::size_t end = package.sections[section++].end;
    if (end > package.text.size() || end < start || end - start != part.size())
      fail("invalid Samba PDF section size");
    std::copy_n(package.text.begin() + static_cast<std::ptrdiff_t>(start), part.size(), part.begin());
  };
  for (Pdf& pdf : package.pdfs) {
    if (pdf.frame.empty()) {
      if (!pdf.streams.empty()) fail("missing Samba PDF frame");
      continue;
    }
    while (section < package.sections.size() && package.sections[section].kind != text::TextKind::kPdfFrame)
      ++section;
    read(pdf.frame, text::TextKind::kPdfFrame);
    for (PdfStream& stream : pdf.streams) read(stream.content, text::TextKind::kPdfPage);
  }
}

}  // namespace silpack::samba
