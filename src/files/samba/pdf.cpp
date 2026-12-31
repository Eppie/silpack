#include "files/samba/pdf.h"

#include <charconv>
#include <cstdint>
#include <map>
#include <string>
#include <string_view>
#include <utility>

#include "core/text/pdf_page.h"
#include "files/samba/zlib_stream.h"

namespace silpack::samba {
namespace {

std::string_view asText(ByteView bytes) { return {reinterpret_cast<const char*>(bytes.data()), bytes.size()}; }

void append(Bytes& bytes, std::string_view text) { bytes.insert(bytes.end(), text.begin(), text.end()); }

constexpr char kAsExpected = '=';

/// The number at the start of `text`, or -1.
std::int64_t readNumber(std::string_view text) {
  std::int64_t number = -1;
  std::from_chars(text.data(), text.data() + text.size(), number);
  return number;
}

std::string tableEntry(std::size_t position) {
  std::string digits = std::to_string(position);
  return std::string(10 - digits.size(), '0') + digits + " 00000 n \n";
}

// Follows a PDF file line by line, and knows which numbers to expect.
class PdfFollower {
 public:
  /// Takes in the next line, which starts at `position` in the file.
  void next(std::string_view line, std::size_t position) {
    inTable_ = (inTable_ && line.size() == kEntrySize) || line.starts_with("xref");
    if (line.starts_with("xref")) {
      tablePosition_ = position;
      entry_ = 0;
      isFirstOfTable_ = true;
    } else if (isFirstOfTable_) {
      isFirstOfTable_ = false;  // this line said how many entries there are
      inTable_ = true;
    } else if (inTable_) {
      ++entry_;
    } else if (line.find(" 0 obj") != std::string_view::npos) {
      positions_[readNumber(line)] = position;
    }
    lastLine_ = line;
  }
  void nextStream(std::size_t size) { streamSize_ = size; }

  /// What the next line should be, if it is one that we know. Empty if not.
  std::string expected() const {
    if (inTable_ && !isFirstOfTable_) {
      const auto found = positions_.find(entry_);
      return found == positions_.end() ? "" : tableEntry(found->second);
    }
    if (lastLine_.ends_with(" 0 obj\n") && streamSize_ > 0) return std::to_string(streamSize_) + "\n";
    if (lastLine_ == "startxref\n") return std::to_string(tablePosition_) + "\n";
    return "";
  }

 private:
  static constexpr std::size_t kEntrySize = 20;

  std::map<std::int64_t, std::size_t> positions_;  // of the objects, by number
  std::size_t streamSize_ = 0;                     // of the latest stream
  bool inTable_ = false;
  bool isFirstOfTable_ = false;
  std::int64_t entry_ = 0;  // the number of the next one
  std::size_t tablePosition_ = 0;
  std::string lastLine_;
};

std::string_view firstLine(std::string_view text) { return text.substr(0, text.find('\n') + 1); }

bool startsStream(std::string_view line) { return line.ends_with("stream\n") && !line.ends_with("endstream\n"); }

/// Whether a stream was taken out before `rest`.
bool isStreamMissing(std::string_view rest) {
  return rest.starts_with("endstream") || rest.starts_with("\nendstream");
}

}  // namespace

Pdf unpackPdf(ByteView file) {
  Pdf pdf;
  PdfFollower follower;
  const std::string_view text = asText(file);
  for (std::size_t position = 0; position < text.size();) {
    std::string_view line = firstLine(text.substr(position));
    if (line.empty()) line = text.substr(position);
    if (line == follower.expected()) {
      append(pdf.frame, {&kAsExpected, 1});
      append(pdf.frame, "\n");
    } else {
      append(pdf.frame, line);
    }
    follower.next(line, position);
    position += line.size();
    if (!startsStream(line)) continue;
    auto stream = decodeZlibPrefix(file.subspan(position));
    if (!stream || !isStreamMissing(text.substr(position + stream->size))) continue;
    follower.nextStream(stream->size);
    position += stream->size;
    pdf.streams.push_back({stream->level, std::move(stream->content)});
  }
  text::PdfPage page;
  page.readFonts(asText(pdf.frame));
  for (PdfStream& stream : pdf.streams) stream.content = page.rewrite(stream.content, true);
  return pdf;
}

Bytes packPdf(const Pdf& pdf) {
  Bytes file;
  PdfFollower follower;
  auto stream = pdf.streams.begin();
  text::PdfPage page;
  page.readFonts(asText(pdf.frame));
  std::string_view rest = asText(pdf.frame);
  while (!rest.empty()) {
    std::string_view line = firstLine(rest);
    if (line.empty()) line = rest;
    rest.remove_prefix(line.size());
    const std::string expected = follower.expected();
    if (line.size() == 2 && line[0] == kAsExpected) line = expected;
    const std::size_t position = file.size();
    append(file, line);
    follower.next(line, position);
    if (startsStream(line) && isStreamMissing(rest) && stream != pdf.streams.end()) {
      const Bytes packed = encodeZlibStream(page.rewrite(stream->content, false), stream->level);
      ++stream;
      file.insert(file.end(), packed.begin(), packed.end());
      follower.nextStream(packed.size());
    }
  }
  return file;
}

}  // namespace silpack::samba
