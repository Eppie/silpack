#include "core/text/structured_text_contexts.h"

#include <algorithm>
#include <array>
#include <string>

#include "core/contexts/plain_text_contexts.h"
#include "core/hash.h"

namespace silpack::text {
namespace {

using Hash = std::optional<std::uint64_t>;
using std::uint64_t;
using Text = ContextOf<TextState>;

uint64_t lastBytes(const TextState& s, int count) {
  return s.history().lastBytes() & ((uint64_t{1} << count * 8) - 1);
}

/// The token so far, and `count` tokens before it.
template <std::size_t count>
Hash tokens(const TextState& s) {
  uint64_t hash = hashOf({s.code().current(), 1});
  for (std::size_t age = 1; age <= count; ++age) hash = hashOf({hash, s.code().previous(age)});
  return hash;
}

/// The token so far, and one or two particular earlier tokens.
template <std::size_t age1, std::size_t age2 = age1>
Hash tokensWithGap(const TextState& s) {
  return hashOf({s.code().current(), age1, s.code().previous(age1), s.code().previous(age2)});
}

/// The token so far, and what the last `count` tokens looked like.
template <std::size_t count>
Hash shape(const TextState& s) {
  constexpr uint64_t kMask = count == 8 ? ~uint64_t{0} : (uint64_t{1} << count % 8 * 8) - 1;
  return hashOf({s.code().current(), s.code().shape() & kMask});
}

// These are for all kinds of text.
constexpr std::array kShared = {
    Text{"token, setting",
         [](const TextState& s) -> Hash {
           return hashOf({s.code().current(), static_cast<uint64_t>(s.code().part()),
                          static_cast<uint64_t>(s.kind()), s.markup().insideTag()});
         }},
    Text{"1 token", tokens<1>},
    Text{"2 tokens", tokens<2>},
    Text{"3 tokens", tokens<3>},
    Text{"4 tokens", tokens<4>},
    Text{"token, second before", tokensWithGap<2>},
    Text{"first token of line",
         [](const TextState& s) -> Hash { return hashOf({s.code().current(), s.code().firstToken(), 4}); }},
    Text{"line, indents",
         [](const TextState& s) -> Hash {
           return hashOf({s.code().line(), s.code().previousIndent(), s.code().endOfPreviousLine()});
         }},
    Text{"line, line before",
         [](const TextState& s) -> Hash { return hashOf({s.code().line(), s.code().previousLine()}); }},
    Text{"above",
         [](const TextState& s) -> Hash {
           return hashOf(
               {s.code().above(0), s.code().above(1), s.code().previous(1), s.code().insideToken()});
         }},
    Text{"above, token",
         [](const TextState& s) -> Hash { return hashOf({s.code().above(0), s.code().current(), 6}); }},
    Text{"like the line before",
         [](const TextState& s) -> Hash {
           const auto like = s.code().likePreviousLine();
           return hashOf({like.byte, like.isSameToken, s.code().likeSimilarLine().byte, lastBytes(s, 1), 9});
         }},
    Text{"like a similar line",
         [](const TextState& s) -> Hash {
           const auto like = s.code().likeSimilarLine();
           return hashOf({like.byte, like.isSameToken, s.code().likePreviousLine().byte, s.code().previous(1),
                          s.code().tokenLength(), 10});
         }},
    Text{"followers of 1 token",
         [](const TextState& s) -> Hash { return hashOf({s.code().current(), s.code().followers(1), 11}); }},
    Text{"followers of 2 tokens",
         [](const TextState& s) -> Hash {
           return hashOf({s.code().current(), s.code().followers(2), s.code().previous(1), 12});
         }},
    Text{"start of file",
         [](const TextState& s) -> Hash {
           if (s.linesBefore() >= 40) return std::nullopt;
           return hashOf({s.linesBefore(), static_cast<uint64_t>(s.kind()), s.code().line(), 13});
         }},
    Text{"token in this file",
         [](const TextState& s) -> Hash { return hashOf({s.code().current(), s.section(), 7}); }},
};

// The rest come in sets of the same size. Only the set for the current kind of text is in
// use, and the contexts at the same place in each set share a table.
constexpr std::size_t kSpecialized = 12;
using Set = std::array<Text, kSpecialized>;

constexpr Set kCode = {{
    {"5 tokens", tokens<5>},
    {"matching code",
     [](const TextState& s) -> Hash {
       const auto& match = s.tokenMatch();
       if (!match.hasGuess()) return tokens<7>(s);
       return hashOf(
           {match.guess(s.history().bytes()), match.quality(), match.relation(), s.code().insideToken(), 31});
     }},
    {"token, third before", tokensWithGap<3>},
    {"matching code, last byte",
     [](const TextState& s) -> Hash {
       const auto& match = s.tokenMatch();
       if (!match.hasGuess()) return tokensWithGap<2, 3>(s);
       return hashOf({match.guess(s.history().bytes()), lastBytes(s, 1), match.quality() / 2, 7});
     }},
    {"shape of 3 tokens", shape<3>},
    {"shape of 5 tokens", shape<5>},
    {"shape of 8 tokens", shape<8>},
    {"argument",
     [](const TextState& s) -> Hash {
       const SourceCodeState& c = s.code();
       return hashOf({c.current(), static_cast<std::uint8_t>(c.bracket()), c.nameOfBracket(), c.argument()});
     }},
    {"bracket, token before",
     [](const TextState& s) -> Hash {
       return hashOf({s.code().current(), s.code().nameOfBracket(), s.code().previous(1)});
     }},
    {"first tokens of 2 lines",
     [](const TextState& s) -> Hash {
       return hashOf({s.code().current(), s.code().firstToken(), s.code().previousFirstToken()});
     }},
    {"line", [](const TextState& s) -> Hash { return hashOf({s.code().line(), 5}); }},
    {"first token, last 2 bytes",
     [](const TextState& s) -> Hash { return hashOf({s.code().firstToken(), lastBytes(s, 2), 8}); }},
}};

/// Expects the letters to go on as they did where they occurred before.
template <auto extra>
Hash letters(const TextState& s) {
  const LetterMatch& match = s.letters();
  if (!match.hasMatch()) return std::nullopt;
  return hashOf({match.expected(), match.expectsGap(), match.isGapPending(), extra(s)});
}
constexpr auto kLetterDetails = [](const TextState& s) {
  return hashOf({s.letters().expectedAfter(), s.letters().lengthLevel() / 2, s.markup().insideTag()});
};
constexpr auto kLetterLastByte = [](const TextState& s) { return hashOf({lastBytes(s, 1), 2}); };
constexpr auto kLetterToken = [](const TextState& s) { return hashOf({s.code().current(), 3}); };

/// The last `count` tags, and everything since.
template <std::size_t count>
Hash tags(const TextState& s) {
  uint64_t hash = s.markup().sinceBracket();
  for (std::size_t age = 0; age < count; ++age) hash = hashOf({hash, s.markup().tag(age)});
  return hash;
}

constexpr Set kMarkup = {{
    {"letters, details", letters<kLetterDetails>},
    {"letters, last byte", letters<kLetterLastByte>},
    {"letters, token", letters<kLetterToken>},
    {"1 tag", tags<1>},
    {"2 tags", tags<2>},
    {"3 tags", tags<3>},
    {"5 tags", tags<5>},
    {"closing tag",
     [](const TextState& s) -> Hash {
       const MarkupState& m = s.markup();
       if (!m.insideTag() || !m.name().starts_with('/')) return std::nullopt;
       return expect(m.expectedClosing(), m.name(), '>');
     }},
    {"2 elements",
     [](const TextState& s) -> Hash {
       return hashOf({s.markup().sinceBracket(), s.markup().element(0), s.markup().element(1), 1});
     }},
    {"element, last 2 bytes",
     [](const TextState& s) -> Hash {
       return hashOf({s.markup().element(0), s.markup().insideTag(), lastBytes(s, 2)});
     }},
    {"element, token",
     [](const TextState& s) -> Hash { return hashOf({s.markup().element(0), s.code().current(), 2}); }},
    {"attribute, token",
     [](const TextState& s) -> Hash {
       if (!s.markup().insideTag())
         return hashOf({s.markup().tag(0), s.code().current(), s.code().previous(1)});
       return hashOf({s.markup().attribute(), s.code().current(), s.markup().insideAttribute()});
     }},
}};

constexpr Set kDocument = {{
    {"letters, details", letters<kLetterDetails>},
    {"letters, last byte", letters<kLetterLastByte>},
    {"letters, token", letters<kLetterToken>},
    {"5 tokens", tokens<5>},
    {"token, third before", tokensWithGap<3>},
    {"token, second and third before", tokensWithGap<2, 3>},
    {"shape of 3 tokens", shape<3>},
    {"shape of 5 tokens", shape<5>},
    {"shape of 8 tokens", shape<8>},
    {"first tokens of 2 lines", kCode[9].value},
    {"line", kCode[10].value},
    {"first token, last 2 bytes", kCode[11].value},
}};

template <auto guess>
Hash move(const TextState& s) {
  if (!s.page().insideMove()) return std::nullopt;
  return guess(s);
}
bool expectsSpace(const TextState& s) { return s.letters().hasMatch() ? s.letters().expectsGap() : true; }
uint64_t asHash(PdfPage::Guess guess) {
  return hashOf({static_cast<std::uint8_t>(guess.next), std::min<std::size_t>(guess.distance, 12)});
}
constexpr auto kLikeLast = [](const TextState& s) {
  return hashOf(
      {asHash(s.page().guessLikeLast(expectsSpace(s))), std::min<std::size_t>(s.page().moveLength(), 8), 1});
};
constexpr auto kLikeLastAndPair = [](const TextState& s) {
  const auto last = s.page().guessLikeLast(expectsSpace(s));
  const auto pair = s.page().guessLikePair(s.letters().expected());
  return hashOf({static_cast<std::uint8_t>(last.next), static_cast<std::uint8_t>(pair.next), expectsSpace(s),
                 s.letters().hasMatch(), 2});
};
constexpr auto kLikePair = [](const TextState& s) {
  return hashOf({asHash(s.page().guessLikePair(s.letters().expected())), s.letters().hasMatch(),
                 std::min<std::size_t>(s.page().moveLength(), 8), 3});
};
constexpr auto kNewLine = [](const TextState& s) {
  return hashOf({static_cast<std::uint8_t>(s.page().guessNewLine()), s.page().position() / 100,
                 s.page().moveLength() == 0, 4});
};
constexpr auto kSpaceOrNot = [](const TextState& s) {
  return hashOf({static_cast<std::uint8_t>(s.page().guessLikeLast(true).next),
                 static_cast<std::uint8_t>(s.page().guessLikeLast(false).next),
                 static_cast<std::uint8_t>(s.page().guessNewLine()), s.page().moveLength() == 0, 5});
};
constexpr auto kLastString = [](const TextState& s) {
  return hashOf({s.page().lastString(), s.code().line(), 6});
};

constexpr Set kPage = {{
    {"letters, details", letters<kLetterDetails>},
    {"letters, last byte", letters<kLetterLastByte>},
    {"letters, token", letters<kLetterToken>},
    {"gap like the last one", move<kLikeLast>},
    {"gap like the last one, or this pair", move<kLikeLastAndPair>},
    {"gap like this pair", move<kLikePair>},
    {"new line", move<kNewLine>},
    {"space or not", move<kSpaceOrNot>},
    {"last string", move<kLastString>},
    {"shape of 5 tokens", shape<5>},
    {"line", kCode[10].value},
    {"shape of 8 tokens", shape<8>},
}};

const Set& setFor(TextKind kind) {
  switch (kind) {
    case TextKind::kCode:
    case TextKind::kScript:
    case TextKind::kPdfFrame: return kCode;
    case TextKind::kMarkup: return kMarkup;
    case TextKind::kPlain:
    case TextKind::kManual:
    case TextKind::kTex: return kDocument;
    case TextKind::kPdfPage: return kPage;
  }
  return kCode;
}

}  // namespace

Array<Context> structuredTextContexts(const TextState& state) {
  Array<Context> contexts;
  bindContexts<TextState>(kShared, state, contexts);
  for (std::size_t i = 0; i < kSpecialized; ++i) {
    contexts.push_back({kCode[i].name, [&state, i]() -> Hash {
                          const Set& set = setFor(state.kind());
                          const Hash value = set[i].value(state);
                          if (!value) return value;
                          return hashOf({*value, static_cast<uint64_t>(&set == &kCode     ? 0
                                                                       : &set == &kMarkup ? 1
                                                                       : &set == &kPage   ? 2
                                                                                          : 3)});
                        }});
  }
  bindContexts(silpack::plainTextContexts().first(8), state.words(), contexts);
  return contexts;
}

}  // namespace silpack::text
