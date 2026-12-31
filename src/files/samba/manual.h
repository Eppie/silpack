#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <map>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

#include "core/bytes.h"

namespace silpack::samba {

// A DocBook source usually comes before the man page it generated.
// Approximate the formatter, then transmit every difference from the real page.
// A page stored at its original tar length is always literal.
class Manuals {
  using View = std::string_view;
  static constexpr std::size_t kLimit = 1 << 20;

 public:
  static bool isPage(View name) { return !name.ends_with('/') && name.find("/docs/manpages/") != View::npos; }

  // The tar and the decoded text both provide stable storage for these views.
  void read(View name, View text) {
    if (name.find("/docbook/manpages/") != View::npos && name.ends_with(".sgml"))
      sources_[leaf(name.substr(0, name.size() - 5))] = text;
  }

  Bytes page(View name, ByteView bytes, std::size_t size, bool restore) {
    const auto source = sources_.extract(leaf(name));
    if (!source.empty() && !prefix_.empty() && size > 0 && size <= kLimit &&
        source.mapped().size() <= 4 * size && (!restore || bytes.size() < size)) {
      const auto guess = format(source.mapped(), size);
      if (!guess.empty()) {
        if (restore) return applyEditScript(guess, bytes, size);
        auto edits = makeEditScript(guess, asText(bytes));
        if (!edits.empty() && edits.size() < size) return edits;
      }
    }
    if (bytes.size() != size) throw std::runtime_error("invalid Samba man page size");
    if (prefix_.empty() && !bytes.empty()) learn(asText(bytes));
    return {bytes.begin(), bytes.end()};
  }

 private:
  static View leaf(View name) { return name.substr(name.rfind('/') + 1); }
  static View asText(ByteView bytes) { return {reinterpret_cast<const char*>(bytes.data()), bytes.size()}; }

  // Keep the common boilerplate and the date field from a literal page.
  void learn(View text) {
    text = text.substr(0, 1024);
    auto start = text.find(".TH \"");
    if (start == View::npos) return;
    auto pos = text.find("\" \"", start + 5);
    if (pos == View::npos) return;
    pos = text.find("\" \"", pos + 3);
    if (pos == View::npos) return;
    auto end = text.find('\n', pos);
    if (end == View::npos) return;
    prefix_ = text.substr(0, start + 5);
    suffix_ = text.substr(pos, end - pos + 1);
  }

  static std::string literal(View s, bool raw) {
    std::string out;
    bool gap = false;
    while (!s.empty()) {
      if (s.starts_with("&lt;") || s.starts_with("&gt;")) {
        out += s[1] == 'l' ? '<' : '>';
        s.remove_prefix(4);
      } else if (s.starts_with("&amp;")) {
        out += '&';
        s.remove_prefix(5);
      } else {
        char ch = s.front();
        s.remove_prefix(1);
        if (!raw && (ch == ' ' || ch == '\t')) {
          if (!gap) out += ' ';
          gap = true;
          continue;
        }
        if (ch == '\\') out += '\\';
        out += ch;
      }
      gap = false;
    }
    return out;
  }

  static void capitalize(std::string& s) {
    for (char& c : s) {
      if (c >= 'a' && c <= 'z') c = static_cast<char>(c - 'a' + 'A');
      if (c == '[' || c == ']') c = ' ';
    }
  }

  static char font(View k) {
    if (k == "filename" || k == "parameter" || k == "replaceable") return 'I';
    if (k == "command" || k == "arg" || k == "envar" || k == "userinput" || k == "term" || k == "emphasis")
      return 'B';
    return 0;
  }

  std::string format(View source, std::size_t size) const {
    auto field = [&](View key) {
      const auto begin = source.find("<" + std::string(key) + ">");
      if (begin == View::npos) return std::string{};
      const auto from = begin + key.size() + 2;
      const auto end = source.find("</" + std::string(key) + ">", from);
      if (end == View::npos || end - from > 1024) return std::string{};
      auto text = literal(source.substr(from, end - from), false);
      std::replace(text.begin(), text.end(), '\n', ' ');
      return text;
    };
    const auto start = source.find("</refnamediv>");
    if (start == View::npos) return {};
    auto name = field("refentrytitle");
    capitalize(name);
    std::string out = prefix_ + name + "\" \"" + field("manvolnum") + suffix_ + ".SH NAME\n" +
                      field("refname") + " \\- " + field("refpurpose") + "\n";
    source.remove_prefix(start);
    // Cap the prediction even for a damaged source. The actual decoded
    // bytes below are bounded separately by the original tar member size.
    const auto limit = size + size / 2 + 1024;
    std::string fonts = "R";
    struct List {
      View name;
      std::size_t count;
    };
    std::vector<List> lists;
    std::vector<int> items;
    View url;
    bool text = false, startLine = true, raw = false, closing = false, afterLink = false;
    bool heading = false, subsection = false, synopsis = false, optional = false, afterList = false;
    while (!source.empty()) {
      if (out.size() > limit || lists.size() > 64 || items.size() > 64 || fonts.size() > 64) return {};
      if (!source.starts_with('<')) {
        auto part = source.substr(0, source.find('<'));
        source.remove_prefix(part.size());
        if (!text) continue;
        // Newlines immediately after opening tags are suppressed. In ordinary
        // paragraphs retain the hard line breaks but drop source indentation.
        if ((raw || !closing) && part.starts_with('\n')) part.remove_prefix(1);
        if (synopsis && part.find_first_not_of(" \t\n") == View::npos) continue;
        if (part.size() > limit) return {};
        auto run = literal(part, raw);
        if (raw) {
          if (run.size() > limit - out.size()) return {};
          out += run;
          continue;
        }
        if (heading) capitalize(run);
        for (char c : run) {
          if (startLine && c == ' ') continue;
          if (startLine && !afterLink && (c == '.' || c == '\'')) out += "\\&";
          if (out.size() >= limit) return {};
          out += c;
          startLine = c == '\n';
          afterLink = false;
        }
        continue;
      }
      // SGML can omit a final '>' just before the next tag.
      source.remove_prefix(1);
      const auto stop = source.find_first_of("<>");
      if (stop == View::npos) return {};
      auto tag = source.substr(0, stop);
      source.remove_prefix(stop + (source[stop] == '>'));
      closing = tag.starts_with('/');
      if (closing) tag.remove_prefix(1);
      const auto k = tag.substr(0, tag.find_first_of(" \t\n"));
      afterLink = closing && k == "ulink";
      if (k == "programlisting" || k == "screen") {
        raw = text = !closing;
        out += closing ? "\n.sp\n.fi\n" : ".sp\n.nf\n";
        if (closing) startLine = true;
      } else if (k == "refsect2" || k == "refsect1") {
        subsection = k == "refsect2" && !closing;
      } else if (k == "title") {
        heading = text = !closing;
        afterList = false;
        startLine = true;
        out += closing ? "\"\n" : subsection ? ".SS \"" : ".SH \"";
      } else if (k == "refsynopsisdiv" && !closing) {
        out += ".SH SYNOPSIS\n";
      } else if (k == "cmdsynopsis") {
        synopsis = text = !closing;
        startLine = true;
        out += closing ? "\n" : ".sp\n";
      } else if (k == "itemizedlist" || k == "variablelist" || k == "orderedlist") {
        if (closing) {
          if (lists.empty()) return {};
          lists.pop_back();
          afterList = true;
          if (!lists.empty()) out += ".RE\n";
        } else {
          if (!lists.empty()) out += ".RS\n";
          lists.push_back({k, 0});
        }
      } else if (k == "listitem") {
        afterList = false;
        if (closing) {
          if (items.empty()) return {};
          items.pop_back();
        } else {
          if (lists.empty()) return {};
          items.push_back(0);
          auto& list = lists.back();
          ++list.count;
          if (list.name == "itemizedlist") out += ".TP 0.2i\n\\(bu\n";
          if (list.name == "orderedlist") out += ".IP " + std::to_string(list.count) + ". \n";
        }
      } else if (k == "term") {
        text = !closing;
        if (text) {
          out += ".TP\n";
          startLine = true;
        }
      } else if (k == "para") {
        text = !closing;
        if (closing) {
          if (!startLine) out += '\n';
          if (afterList) out += ".PP\n";
        } else {
          if (items.empty() || afterList)
            out += ".PP\n";
          else if (items.back())
            out += '\n';
          if (!items.empty()) ++items.back();
        }
        startLine = true;
      } else if (k == "ulink") {
        if (!closing) {
          const auto a = tag.find("url=\"");
          url = a == View::npos ? View{} : tag.substr(a + 5);
          url = url.substr(0, url.find('"'));
        } else {
          if (url.size() > 1024) return {};
          if (url.find(':') != View::npos) {
            out += " <URL:";
            out += url;
            out += '>';
          } else
            startLine = true;
          url = {};
        }
      }
      if (char f = font(k)) {
        const char previous = fonts.back();
        if (!closing) {
          if (k == "arg") {
            optional = tag.find("req") == View::npos;
            out += optional ? " [ " : " ";
          }
          fonts += f;
        } else {
          if (fonts.size() == 1) return {};
          fonts.pop_back();
        }
        if (fonts.back() != previous) {
          out += "\\f";
          out += fonts.back();
        }
        if (closing && k == "arg" && optional) out += " ] ";
        if (closing && k == "term") {
          out += '\n';
          startLine = true;
        }
      }
    }
    if (out.size() > limit) return {};
    return out;
  }

  // Send (matched bytes + 1, skipped bytes, replacement length, replacement)
  // until zero, then copy the matching tail. Only the encoder searches.
  static Bytes makeEditScript(View guess, View real) {
    Bytes edits;
    auto writeUleb128 = [&](std::size_t n) {
      while (n >= 128) {
        edits.push_back(static_cast<std::uint8_t>((n & 127) | 128));
        n >>= 7;
      }
      edits.push_back(static_cast<std::uint8_t>(n));
    };
    for (unsigned count = 0; count < 128; ++count) {
      std::size_t match = 0;
      while (match < std::min(guess.size(), real.size()) && guess[match] == real[match]) ++match;
      guess.remove_prefix(match);
      real.remove_prefix(match);
      if (guess.empty() && real.empty()) {
        edits.push_back(0);
        return edits;
      }
      std::size_t drop = guess.size(), add = real.size();
      auto align = [&](std::size_t window, std::size_t run) {
        const auto scan = guess.substr(0, window + run);
        for (std::size_t j = 0; j < window && j + run <= real.size() && j < drop + add; ++j) {
          const auto i = scan.find(real.substr(j, run));
          if (i != View::npos && i + j < drop + add) {
            drop = i;
            add = j;
          }
        }
        return drop < guess.size();
      };
      // Prefer long matches to incidental copies of common formatting.
      // A section may have disappeared entirely between revisions.
      if (!align(112, 48)) {
        const auto resume = guess.substr(0, 4096).find(real.substr(0, 48));
        if (real.size() >= 48 && resume != View::npos) {
          drop = resume;
          add = 0;
        } else if (!align(64, 8))
          align(1024, 8);
      }
      writeUleb128(match + 1);
      writeUleb128(drop);
      writeUleb128(add);
      edits.insert(edits.end(), real.begin(), real.begin() + static_cast<std::ptrdiff_t>(add));
      guess.remove_prefix(drop);
      real.remove_prefix(add);
    }
    return {};
  }

  static Bytes applyEditScript(View guess, ByteView edits, std::size_t size) {
    const auto invalid = []() { return std::runtime_error("bad Samba man page edits"); };
    auto readUleb128 = [&]() {
      std::size_t n = 0;
      for (unsigned shift = 0; shift <= 21 && !edits.empty(); shift += 7) {
        const auto b = edits.front();
        edits = edits.subspan(1);
        n |= std::size_t(b & 127) << shift;
        if (b < 128) return n;
      }
      throw invalid();
    };
    Bytes out;
    auto copy = [&](std::size_t n) {
      if (n > guess.size() || n > size - out.size()) throw invalid();
      const auto part = guess.substr(0, n);
      out.insert(out.end(), part.begin(), part.end());
      guess.remove_prefix(n);
    };
    while (const auto match = readUleb128()) {
      copy(match - 1);
      const auto drop = readUleb128(), add = readUleb128();
      if ((!drop && !add) || drop > guess.size() || add > edits.size() || add > size - out.size())
        throw invalid();
      guess.remove_prefix(drop);
      const auto part = edits.first(add);
      out.insert(out.end(), part.begin(), part.end());
      edits = edits.subspan(add);
    }
    if (!edits.empty() || guess.size() != size - out.size()) throw invalid();
    copy(guess.size());
    return out;
  }

  std::map<View, View> sources_;
  std::string prefix_, suffix_;
};

}  // namespace silpack::samba
