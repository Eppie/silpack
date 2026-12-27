#pragma once

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>
#include <unordered_map>
#include <vector>

#include "core/bytes.h"
#include "core/hash.h"
#include "core/model/logistic.h"
#include "files/samba/code_state.h"

namespace silpack::samba {

// A short list of candidate names for an expression in C. Prefer names declared
// in the current function, and fields on the right kind of object. The parser
// recognizes only simple declarations. A missed declaration just leaves the
// network's usual spelling probabilities in effect.
class ScopeForecast {
  using Id = std::uint64_t;
  using Byte = std::uint8_t;
  using Chances = std::span<const float>;

  struct Name {
    std::size_t start = 0;
    std::size_t size = 0;
    Id key = 0;
  };
  struct Variable {
    Name name;
    Id type = 0;
    std::size_t depth = 0;
    std::size_t parameter = 0;
    std::size_t last = 0;
    std::size_t uses = 0;
    std::size_t stars = 0;
    Id call = 0;
    Byte before = 0;
  };
  using List = std::vector<Variable>;
  static constexpr std::size_t kLimit = 32;
  static constexpr std::size_t kFactors = 30;
  static constexpr std::size_t kBins = 1u << 17;
  struct Candidate {
    Name name;
    std::array<std::uint32_t, kFactors> slots;
    float chance;
    bool possible;
    Id kind, type;
  };
  struct Weight {
    float value = 0.0f;
    float squares = 2.0f;
  };

  static bool digit(Byte c) { return c >= '0' && c <= '9'; }
  static bool initial(Byte c) { return c == '_' || ((c | 32) >= 'a' && (c | 32) <= 'z'); }
  static bool isControl(std::string_view word) {
    return word == "if" || word == "while" || word == "do" || word == "else" || word == "break" ||
           word == "switch" || word == "goto" || word == "return" || word == "case" || word == "continue" ||
           word == "for" || word == "sizeof";
  }
  static bool modifier(std::string_view word) {
    return word == "static" || word == "typedef" || word == "const" || word == "unsigned" ||
           word == "signed" || word == "extern" || word == "volatile" || word == "struct" ||
           word == "union" || word == "enum" || word == "register";
  }

  // A simple declaration starts with a type and possibly some stars.
  // Commas continue that type in a local declaration. In a parameter
  // list they introduce a new one.
  void startDeclaration() {
    declaration_ = true;
    declared_ = false;
    type_ = 0;
    stars_ = 0;
  }
  void clearBody() {
    locals_.clear();
    body_ = 0;
    record_ = 0;
    function_ = 0;
    parentheses_ = 0;
    startDeclaration();
  }
  void punctuation(Byte c, bool inFirstColumn) {
    if (c <= ' ') return;
    const bool parameter = !body_ && parentheses_ == 1;
    field_ = (c == '.' || (c == '>' && previous_ == '-')) ? receiver_ : 0;
    previous_ = c;
    if (c == '{') {
      if (!body_) {
        record_ = function_ ? 0 : type_;
        parentheses_ = 0;
      }
      ++body_;
      startDeclaration();
    } else if (c == '}') {
      if (inFirstColumn || body_ <= 1) {
        clearBody();
      } else {
        --body_;
        while (!locals_.empty() && locals_.back().depth > body_) locals_.pop_back();
        startDeclaration();
      }
    } else if (c == '(') {
      if (!body_ && !parentheses_) {
        function_ = previousName_;
        argument_ = 0;
        locals_.clear();
        startDeclaration();
      } else {
        declaration_ = false;
      }
      ++parentheses_;
    } else if (c == ')') {
      if (parentheses_) --parentheses_;
      declaration_ = false;
    } else if (c == ';') {
      if (!body_) clearBody();
      startDeclaration();
    } else if (c == ',' && parameter) {
      ++argument_;
      startDeclaration();
    } else if (c == ',' && !parentheses_ && declared_) {
      declaration_ = true;
      stars_ = 0;
    } else if (c == '*' && declaration_) {
      ++stars_;
    } else if (c != '/') {
      declaration_ = false;
    }
  }

  // The same call position can contain different names of one type.
  // Learn from the signatures as well as the actual arguments.
  void observeRole(Id call, Id name, Id type) {
    if (!call) return;
    ++hits_[hashOf({call, 0, name})];
    if (type) ++hits_[hashOf({call, 1, type})];
  }

  std::size_t hits(Id key) const {
    const auto it = hits_.find(key);
    return it == hits_.end() ? 0u : static_cast<std::size_t>(std::bit_width(it->second));
  }

  void declare(std::size_t at) {
    const auto parameter = body_ ? 0 : argument_ + 1;
    Variable v{name_, type_, std::max<std::size_t>(1, body_), parameter, at};
    v.stars = stars_;
    semanticRole_ = 1u + (body_ ? record_ ? 1u : 2u : 0u) + (stars_ ? 3u : 0u);
    semanticType_ = type_;
    if (record_) {
      auto& vars = fields_[record_];
      auto it = std::ranges::find_if(vars, [&](const Variable& old) { return old.name.key == name_.key; });
      if (it == vars.end()) {
        if (vars.size() < 256) vars.push_back(v);
      } else
        it->type = type_;
    } else if (body_ || parentheses_ == 1) {
      if (locals_.size() < 256) locals_.push_back(v);
      if (function_ && parameter) observeRole(hashOf({function_, argument_}), name_.key, type_);
    }
  }

  void finishName(const Bytes& bytes) {
    const std::string_view spelling(reinterpret_cast<const char*>(bytes.data()) + name_.start, name_.size);
    const bool number = digit(bytes[name_.start]);
    if (!number) learn(bytes.back());
    previousName_ = name_.key;
    receiver_ = name_.key;
    bool reference = body_ && !record_ && !declaration_;
    if (number || isControl(spelling)) {
      declaration_ = false;
      reference = false;
    } else if (declaration_) {
      reference = false;
      if (!modifier(spelling)) {
        if (!type_) {
          type_ = name_.key;
          // At the start of a line a local variable can be mistaken for a type.
          reference = body_ && !record_;
        } else {
          receiver_ = type_;
          declare(bytes.size());
          declared_ = true;
          declaration_ = false;
        }
      }
    }
    if (reference) {
      auto& vars = field_ ? fields_[field_] : locals_;
      auto it = std::find_if(vars.rbegin(), vars.rend(),
                             [&](const Variable& v) { return v.name.key == name_.key; });
      if (it == vars.rend() && field_ && vars.size() < 256) {
        vars.push_back({name_});
        it = vars.rbegin();
      }
      Id type = 0;
      if (it != vars.rend()) {
        it->last = bytes.size();
        ++it->uses;
        it->call = call_;
        it->before = previous_;
        type = it->type;
        if (type) receiver_ = type;
        semanticRole_ = 7u + (it->stars ? 3u : 0u) + (field_ ? 2u : it->parameter ? 1u : 0u);
        semanticType_ = type;
        // Keep recently accessed fields in the short list even on large records.
        if (field_ && it != vars.rbegin()) std::rotate(it.base() - 1, it.base(), vars.end());
      }
      observeRole(call_, name_.key, type);
    }
    previous_ = number ? '0' : 'a';
    field_ = 0;
    name_ = {};
  }

  // Predict the name given that the next token is an identifier. Give
  // a choice of "another name" a fixed score of zero. The weights of
  // the other choices are learned after seeing each complete identifier.
  void rank(const List& vars, const CodeState& code, std::size_t at) {
    float total = 1.0f;
    const Id syntax = code.shape() & 0xFFFF;
    const Id role = (field_ ? 4u : 0u) + (call_ ? 2u : 0u) + (declaration_ ? 1u : 0u);
    for (auto it = vars.rbegin(); it != vars.rend() && count_ < kLimit; ++it) {
      const auto& v = *it;
      auto& offer = offers_[count_++];
      offer.name = v.name;
      offer.possible = true;
      offer.kind = (field_ ? 8u : 0u) + (v.parameter ? 4u : 0u) + std::min<std::size_t>(v.stars, 3);
      offer.type = hashOf({v.type, v.stars});
      const Id age = static_cast<Id>(std::bit_width(at - v.last));
      const Id uses = static_cast<Id>(std::bit_width(v.uses));
      const Id order = static_cast<Id>(vars.rend() - it);
      const Id nameHits = call_ ? hits(hashOf({call_, 0, v.name.key})) : 0;
      const Id typeHits = call_ && v.type ? hits(hashOf({call_, 1, v.type})) : 0;
      const Id parameter = std::min<std::size_t>(v.parameter, 8);
      const Id like =
          (v.name.key == previousName_) + 2u * (v.before == previous_) + 4u * (v.call && v.call == call_);
      const std::array<Id, kFactors> factors = {role,
                                                age,
                                                uses,
                                                previous_,
                                                syntax,
                                                parameter,
                                                like,
                                                std::min<std::size_t>(vars.size(), 16),
                                                std::min<Id>(order, 16),
                                                nameHits,
                                                typeHits,
                                                hashOf({nameHits, typeHits}),
                                                hashOf({parameter, code.argument(), role}),
                                                hashOf({age, role, like}),
                                                hashOf({uses, age, role}),
                                                hashOf({v.name.key, role}),
                                                hashOf({v.type, role}),
                                                hashOf({v.type, previous_}),
                                                hashOf({v.name.key, previous_}),
                                                hashOf({v.name.key, previousName_}),
                                                hashOf({v.name.key, call_}),
                                                hashOf({v.type, call_}),
                                                hashOf({syntax, like}),
                                                hashOf({previous_, parameter}),
                                                hashOf({call_, role}),
                                                hashOf({v.stars, previous_}),
                                                hashOf({v.stars, call_}),
                                                hashOf({v.stars, syntax}),
                                                hashOf({age, previous_}),
                                                hashOf({v.name.size, role})};
      float score = field_ ? -2.0f : -3.0f;
      for (std::size_t f = 0; f < factors.size(); ++f) {
        const auto slot = static_cast<std::uint32_t>(hashOf({f, factors[f], field_ != 0}) & (kBins - 1));
        offer.slots[f] = slot;
        score += weights_[slot].value;
      }
      offer.chance = exponential(std::clamp(score, -12.0f, 12.0f));
      total += offer.chance;
    }
    for (std::size_t i = 0; i < count_; ++i) offers_[i].chance /= total;
    escape_ = 1.0f / total;
  }

  void offer(const CodeState& code, std::size_t at) {
    count_ = 0;
    shape_ = code.shape() & 0xffffffu;
    call_ = 0;
    if (!body_ || record_ || (declaration_ && type_)) return;
    if (code.nameOfBracket() &&
        (previous_ == '(' || previous_ == ',' || previous_ == '&' || previous_ == '*'))
      call_ = hashOf({code.nameOfBracket(), code.argument()});
    if (field_) {
      const auto found = fields_.find(field_);
      if (found != fields_.end()) rank(found->second, code, at);
    } else if (!locals_.empty()) {
      rank(locals_, code, at);
    }
  }

  // Combine knowledge of how a name is used with the type of the expression
  // before it. A pointer often precedes an arrow and an index precedes "]".
  struct Endings {
    struct Count {
      Byte stop;
      float times;
    };
    void see(Byte c) {
      auto it = std::ranges::find(items, c, &Count::stop);
      if (it == items.end())
        items.push_back({c, 1.0f});
      else
        ++it->times;
      ++total;
    }
    std::vector<Count> items;
    float total = 0.0f;
  };
  std::array<Id, 6> keys(const Candidate& word) const {
    return {hashOf({1, word.kind, previous_}), hashOf({2, word.type}),        hashOf({3, word.kind, call_}),
            hashOf({4, word.type, previous_}), hashOf({5, word.type, call_}), hashOf({6, word.kind, shape_})};
  }

  float stops(float amount) {
    for (std::size_t i = 0; i < count_; ++i) {
      const auto& item = offers_[i];
      if (!item.possible || item.name.size != name_.size) continue;
      for (auto key : keys(item)) {
        auto found = stops_.find(key);
        if (found == stops_.end()) continue;
        const auto& v = found->second;
        const float part = amount * 0.18f / (v.total + 5.0f);
        amount -= part * v.total;
        for (const auto& c : v.items) chances_[c.stop] += c.times * part;
      }
      break;
    }
    return amount;
  }

  void learn(Byte stop) {
    bool seen = false;
    for (std::size_t i = 0; i < count_; ++i) {
      const auto& offer = offers_[i];
      const bool match = !seen && name_.key == offer.name.key;
      if (match)
        for (auto key : keys(offer)) stops_[key].see(stop);
      seen = seen || match;
      const float error = (match ? 1.0f : 0.0f) - offer.chance;
      for (auto slot : offer.slots) {
        auto& w = weights_[slot];
        w.squares += error * error;
        w.value += 0.12f * error / std::sqrt(w.squares);
      }
    }
  }

  // Condition on the prefix already read. The probability of a name
  // outside our list falls as its letters become less likely according
  // to the spelling network. At a word boundary, keep the network's
  // probability of starting a name in the first place.
  void predict(const Bytes& bytes, Chances base) {
    const bool start = !name_.size;
    float available = start ? 0.0f : 1.0f;
    float stop = 0.0f;
    for (std::size_t i = 0; i < 256; ++i) {
      const auto c = static_cast<Byte>(i);
      if (initial(c)) {
        if (start) available += base[i];
      } else if (!digit(c))
        stop += base[i];
      outside_[i] = base[i];
    }
    if (start) {
      const float reset = 1.0f / std::max(available, 0.001f);
      for (auto& p : outside_) p *= reset;
    }
    float mass = 0.0f, end = 0.0f;
    for (std::size_t i = 0; i < count_; ++i) {
      const auto& item = offers_[i];
      if (!item.possible) continue;
      mass += item.chance;
      if (item.name.size == name_.size) end += item.chance;
    }
    if (mass <= 0.0f) return;
    const float fraction = (start ? 0.82f : 0.93f) / (mass + escape_);
    const float keep = 1.0f - mass * fraction;
    chances_.fill(0.0f);
    const float finish = (end > 0.0f ? stops(end * fraction) : 0.0f) / std::max(stop, 0.0000001f);
    for (std::size_t i = 0; i < 256; ++i) {
      const auto c = static_cast<Byte>(i);
      const bool word = initial(c) || (!start && digit(c));
      chances_[i] += base[i] * (word ? keep : start ? 1.0f : keep + finish);
    }
    for (std::size_t i = 0; i < count_; ++i) {
      const auto& item = offers_[i];
      if (!item.possible || item.name.size <= name_.size) continue;
      const auto byte = bytes[item.name.start + name_.size];
      chances_[byte] += available * item.chance * fraction;
    }
    correction(base);
    ready_ = true;
  }

  // The mixer gets the spelling forecast separately. Give it only the
  // change in odds for each bit. For example, the first bit compares
  // the total probability of 0..127 with that of 128..255. Multiply
  // the new odds by the old odds inverted, then normalize the result.
  void correction(Chances base) {
    std::array<float, 512> old{}, adjusted{}, result{};
    for (std::size_t i = 0; i < 256; ++i) {
      old[i + 256] = base[i];
      adjusted[i + 256] = chances_[i];
    }
    for (std::size_t i = 255; i > 0; --i) {
      old[i] = old[i * 2] + old[i * 2 + 1];
      adjusted[i] = adjusted[i * 2] + adjusted[i * 2 + 1];
    }
    result[1] = 1.0f;
    for (std::size_t i = 1; i < 256; ++i) {
      const float left = adjusted[2 * i] * old[2 * i + 1];
      const float right = adjusted[2 * i + 1] * old[2 * i];
      const float sum = left + right;
      const float fraction = sum > 1e-20f ? left / sum : 0.5f;
      result[2 * i] = result[i] * std::clamp(fraction, 0.01f, 0.99f);
      result[2 * i + 1] = result[i] - result[2 * i];
    }
    std::copy_n(result.begin() + 256, 256, chances_.begin());
  }

 public:
  // Forget local names between files. The field lists and call signatures
  // can still be used by later files in the same history.
  void reset() {
    clearBody();
    name_ = {};
    semanticRole_ = 0;
    semanticType_ = 0;
    previous_ = 0;
    previousName_ = field_ = receiver_ = call_ = 0;
    count_ = 0;
    ready_ = false;
  }

  std::uint32_t semanticRole() const { return semanticRole_; }
  Id semanticType() const { return semanticType_; }
  // Run after CodeState consumes a byte. Keep name offsets relative to
  // the shared history so that fields can be reused across source files.
  void observe(const Bytes& bytes, const CodeState& code) {
    semanticRole_ = 0;
    semanticType_ = 0;
    const Byte c = bytes.back();
    ready_ = false;
    if (code.part() != CodeState::Part::kCode) {
      count_ = 0;
      name_ = {};
      return;
    }
    if (initial(c) || digit(c)) {
      if (!name_.size) name_.start = bytes.size() - 1;
      if (count_) {
        escape_ *= std::clamp(outside_[c], 0.002f, 1.0f);
        for (std::size_t i = 0; i < count_; ++i) {
          auto& item = offers_[i];
          if (item.possible && (item.name.size <= name_.size || bytes[item.name.start + name_.size] != c))
            item.possible = false;
        }
      }
      ++name_.size;
      name_.key = hashOf({name_.key, c});
    } else {
      if (c <= ' ' && !name_.size && count_) return;
      if (name_.size) finishName(bytes);
      punctuation(c, bytes.size() >= 2 && bytes[bytes.size() - 2] == '\n');
      offer(code, bytes.size());
    }
  }

  // Run after the spelling network has seen the same byte.
  void forecast(const Bytes& bytes, Chances base) {
    if (count_) predict(bytes, base);
  }

  Chances chances() const {
    static constexpr auto neutral = [] {
      std::array<float, 256> p{};
      p.fill(1.0f / 256);
      return p;
    }();
    return ready_ ? Chances(chances_) : Chances(neutral);
  }

 private:
  std::vector<Weight> weights_{kBins};
  std::unordered_map<Id, List> fields_;
  std::unordered_map<Id, std::size_t> hits_;
  List locals_;
  std::array<Candidate, kLimit> offers_{};
  std::array<float, 256> chances_{};
  std::array<float, 256> outside_{};
  std::size_t count_ = 0;
  float escape_ = 1.0f;
  bool ready_ = false;
  std::size_t body_ = 0, parentheses_ = 0, argument_ = 0;
  Id previousName_ = 0, receiver_ = 0, field_ = 0, call_ = 0;
  Id function_ = 0, record_ = 0, type_ = 0;
  Byte previous_ = 0;
  bool declaration_ = true, declared_ = false;
  std::size_t stars_ = 0;
  std::uint32_t semanticRole_ = 0;
  Id semanticType_ = 0;
  Id shape_ = 0;
  std::unordered_map<Id, Endings> stops_;
  Name name_;
};

}  // namespace silpack::samba
