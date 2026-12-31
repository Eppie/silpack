#include "files/mozilla/object_coder.h"

#include <algorithm>
#include <array>
#include <future>
#include <optional>
#include <string_view>
#include <unordered_map>
#include <utility>

#include "core/hash.h"
#include "core/little_endian.h"
#include "core/parallel.h"
#include "files/mozilla/alpha.h"
#include "files/mozilla/ecoff_record_coder.h"
#include "files/mozilla/guessed_number.h"
#include "files/mozilla/jump_hints.h"
#include "files/mozilla/link_order.h"
#include "files/mozilla/relocation_coder.h"

namespace silpack::mozilla {
namespace {

using std::uint32_t;
using std::uint64_t;

constexpr std::size_t kMaxSections = 30;
constexpr std::array<std::string_view, 6> kDataSections = {".data",  ".rdata", ".sdata",
                                                           ".xdata", ".lit8",  ".lit4"};
// Coded together with others, or derived from them.
constexpr std::array<std::string_view, 9> kTables = {".dynstr", ".rconst", ".dynsym", ".rel.dyn", ".got",
                                                     ".pdata",  ".hash",   ".msym",   ".text"};

bool isData(const Section& section) {
  return std::ranges::find(kDataSections, section.name) != kDataSections.end();
}
bool isTable(const Section& section) { return std::ranges::find(kTables, section.name) != kTables.end(); }

std::span<std::uint8_t> partOf(Bytes& contents, const Section& section) {
  return std::span(contents).subspan(section.offset, section.size);
}

// The table of symbols. Most of its values come in some order.
class DynamicSymbolTableCoder {
 public:
  explicit DynamicSymbolTableCoder(SymbolCoder& coder) : coder_(coder) {}

  void code(Bytes& contents, const EcoffLayout& layout) {
    const Section& table = layout.section(".dynsym");
    const ByteView text = sectionBytes(contents, layout, ".dynstr");
    ends_.clear();
    previous_ = {};
    std::size_t next = 0;
    for (std::size_t i = 0; i < table.size / Library::kSymbolSize; ++i) {
      const std::size_t entry = table.offset + i * Library::kSymbolSize;
      const auto codeField = [&](std::size_t offset, std::size_t size, GuessedNumber& model,
                                 GuessedNumber::Guesses guesses, std::initializer_list<uint64_t> contexts) {
        const uint64_t value =
            model.code(coder_, readLittleEndian(contents, entry + offset, size), size, guesses, contexts);
        writeLittleEndian(contents, entry + offset, size, value);
        return value;
      };
      const std::size_t start = codeField(0, 4, starts_, {next}, {0});
      const auto begin = text.begin() + static_cast<std::ptrdiff_t>(std::min(start, text.size()));
      const std::string_view name(reinterpret_cast<const char*>(text.data()) + (begin - text.begin()),
                                  static_cast<std::size_t>(std::find(begin, text.end(), 0) - begin));
      next = start + name.size() + 1;
      const auto follower = unusedNext_.find(unused_);
      const auto [two, four] = unusedHistory_.predict(unused_);
      const uint64_t unused =
          codeField(4, 4, unusedModel_,
                    {follower == unusedNext_.end() ? std::nullopt : std::optional<uint64_t>(follower->second),
                     0, two, four},
                    {unused_, i < 14});
      unusedHistory_.observe(unused_, static_cast<uint32_t>(unused));
      unusedNext_[unused_] = static_cast<uint32_t>(unused);
      unused_ = static_cast<uint32_t>(unused);
      const uint64_t nameHash = hashText(name);
      const uint64_t prefix = hashText(name.substr(0, 5));
      Known& known = known_[nameHash];
      Symbol symbol;
      const uint64_t kinds =
          codeField(20, 4, kinds_, {previous_.kind | previous_.section << 16, known.kinds, kindOf_[prefix]},
                    {hashOf({previous_.kind, previous_.section, prefix}),
                     hashOf({known.kinds.value_or(0), previous_.kind, previous_.section}),
                     std::min<std::size_t>(i, 14), hashOf({prefix})});
      kindOf_[prefix] = kinds;
      symbol.kind = static_cast<uint32_t>(kinds & 0xFFFF);
      symbol.section = static_cast<uint32_t>(kinds >> 16);
      symbol.size =
          static_cast<uint32_t>(codeField(16, 4, sizes_, {known.size, 0, previous_.size},
                                          {kinds, hashOf({kinds, prefix}), hashOf({kinds, previous_.size})}));
      if (!symbol.isProcedure()) {
        uint64_t& last = ends_[hashOf({symbol.section, prefix})];
        const uint64_t end = previous_.value + previous_.size;
        const uint64_t address = i < 14 ? layout.section(name).address : 0;
        const uint64_t value = readLittleEndian(contents, entry + 8, 8);
        const auto guess = values_.codeGuess(coder_, value,
                                             {address == 0 ? std::nullopt : std::optional(address),
                                              known.value, end, (end + 7) & ~uint64_t{7}, last, 0},
                                             {kinds, hashOf({kinds, prefix}), hashOf({kinds, symbol.size}),
                                              hashOf({kinds, previous_.kind, previous_.section})});
        // Otherwise, it is a bit after the last one of the same kind.
        symbol.value =
            guess ? *guess
                  : last + distances_.code(coder_, value - last, 8, {}, {kinds, hashOf({kinds, prefix})});
        writeLittleEndian(contents, entry + 8, 8, symbol.value);
        last = symbol.value + symbol.size;
        previous_.value = symbol.value;
      }
      known = {.kinds = kinds, .size = symbol.size, .value = symbol.value};
      previous_.kind = symbol.kind;
      previous_.section = symbol.section;
      previous_.size = symbol.size;
    }
  }

 private:
  // About a name in an earlier library.
  struct Known {
    std::optional<uint64_t> kinds;
    std::optional<uint64_t> size;
    std::optional<uint64_t> value;
  };

  SymbolCoder& coder_;
  GuessedNumber starts_{{.guesses = 1, .contexts = 1}};
  UnusedHistory unusedHistory_;
  GuessedNumber unusedModel_{{.guesses = 4, .contexts = 2}};
  GuessedNumber kinds_{{.guesses = 3, .contexts = 4}};
  GuessedNumber sizes_{{.guesses = 3, .contexts = 3}};
  GuessedNumber values_{{.guesses = 6, .contexts = 4}};
  GuessedNumber distances_{{.guesses = 1, .contexts = 2}};
  std::unordered_map<uint64_t, Known> known_;
  std::unordered_map<uint64_t, uint64_t> kindOf_;  // by the start of the name
  std::unordered_map<uint64_t, uint64_t> ends_;
  std::unordered_map<uint32_t, uint32_t> unusedNext_;
  uint32_t unused_ = 0;
  Symbol previous_;
};

// The table that says where procedures start, and where to find how they save registers.
class ProcedureTableCoder {
 public:
  explicit ProcedureTableCoder(SymbolCoder& coder) : coder_(coder) {}

  void code(Bytes& contents, const Library& library) {
    const Section& table = library.layout.section(".pdata");
    const Section& text = library.layout.section(".text");
    uint64_t target = library.layout.section(".xdata").address - 8;
    std::size_t next = 0;
    for (std::size_t i = 0; i < table.size / Library::kProcedureSize; ++i) {
      const std::size_t entry = table.offset + i * Library::kProcedureSize;
      const uint64_t address = table.address + i * Library::kProcedureSize;
      const std::optional<uint64_t> start =
          next < library.procedures.size()
              ? std::optional((library.procedures[next] - table.address) & 0xFFFFFFFF)
              : std::nullopt;
      const uint64_t begin =
          starts_.code(coder_, readLittleEndian(contents, entry, 4), 4, {start}, {start.has_value()});
      writeLittleEndian(contents, entry, 4, begin);
      if (begin == start) ++next;

      const uint64_t place = table.address + static_cast<uint64_t>(static_cast<std::int32_t>(begin));
      const uint64_t shape = text.contains(place) ? shapeOf(contents, text.offset + (place - text.address),
                                                            text.offset + text.size)
                                                  : 0;
      const auto pointerTo = [&](uint64_t goal) { return std::optional((goal - address - 4) & 0xFFFFFFFF); };
      const uint64_t pointer = pointers_.code(
          coder_, readLittleEndian(contents, entry + 4, 4), 4,
          {0, pointerTo(target + 8), pointerTo(target), pointerTo(target + 16)}, {shape, shape & 1});
      writeLittleEndian(contents, entry + 4, 4, pointer);
      if (pointer != 0) target = address + 4 + static_cast<uint64_t>(static_cast<std::int32_t>(pointer));
    }
  }

 private:
  /// Says how a procedure sets up its stack.
  static uint64_t shapeOf(ByteView contents, std::size_t offset, std::size_t end) {
    constexpr std::size_t kInstructions = 8;
    for (std::size_t i = 0; i < kInstructions && offset + 4 <= end; ++i, offset += 4) {
      const auto word = static_cast<uint32_t>(readLittleEndian(contents, offset, 4));
      if (word >> 16 == (kLoadAddress << 10 | kStackPointer << 5 | kStackPointer))
        return hashOf({word & 0xFFFF, i}) | 1;
      if (word >> 26 == kJump) return hashOf({i}) & ~uint64_t{1};
    }
    return 2;
  }

  SymbolCoder& coder_;
  GuessedNumber starts_{{.guesses = 1, .contexts = 1}};
  GuessedNumber pointers_{{.guesses = 4, .contexts = 2}};
};

// The global offset table: addresses of everything that the code refers to in other libraries, or
// that other libraries may replace.
class GotCoder {
 public:
  explicit GotCoder(SymbolCoder& coder) : coder_(coder) {}

  /// Tells about the symbols of a library. It takes all of them before the first table.
  void addDefinitions(const Library& library) {
    for (const Symbol& symbol : library.symbols) {
      if (symbol.section != 0 && symbol.section != kCommon)
        definitions_.try_emplace(symbol.nameId, symbol.value);
    }
  }

  void code(Bytes& contents, const Library& library) {
    const Section& table = library.layout.section(".got");
    uint64_t last = 0;
    cursors_.fill(0);
    recent_ = 0;
    for (std::size_t i = 0; i < table.size / 8; ++i) {
      const std::size_t entry = table.offset + 8 * i;
      const auto symbol = library.symbolOfGotEntry(i);
      uint64_t value = readLittleEndian(contents, entry, 8);
      if (symbol) {
        const Symbol& about = library.symbols[*symbol];
        const auto before = find(values_, about.nameId);
        const auto definition = find(definitions_, about.nameId);
        const uint64_t state = hashOf({before.has_value(), before == about.value, definition.has_value(),
                                       definition == about.value, before == definition});
        value = named_.code(coder_, value, 8, {before, about.value, definition, 0},
                            {hashOf({about.section, about.kind, state}), hashOf({state, wasOwn_}),
                             hashOf({about.nameId, state})});
        wasOwn_ = (wasOwn_ << 1 | static_cast<uint32_t>(value == about.value)) & 0xFF;
        values_[about.nameId] = value;
      } else {
        const auto guess =
            unnamed_.codeGuess(coder_, value, {last + 0x10000, last, 0}, {std::min<std::size_t>(i, 3)});
        value = guess ? *guess : localPointer(value, library);
        last = value;
      }
      writeLittleEndian(contents, entry, 8, value);
    }
  }

 private:
  // Local references usually ascend within each section. Addresses of
  // procedures are more regular still when counted by their entries in .pdata.
  uint64_t localPointer(uint64_t value, const Library& library) {
    constexpr std::array<std::string_view, 5> parts = {".rconst", ".rdata", ".data", ".sdata", ".text"};
    constexpr uint32_t kOther = 0, kProcedureNumber = 1, kFirstSection = 2;
    const auto& procedures = library.procedures;
    const auto entry = std::ranges::lower_bound(procedures, value);
    uint32_t kind = kOther;
    if (entry != procedures.end() && *entry == value) {
      kind = kProcedureNumber;
    } else if (value % 8 == 0) {
      for (uint32_t i = 0; i < parts.size(); ++i) {
        if (library.layout.section(parts[i]).contains(value)) kind = kFirstSection + i;
      }
    }
    kind =
        coder_.code(parts_, kind, {recent_ & 7, recent_ & 63, recent_ & 511, recent_ & 4095, recent_ == 0});
    uint64_t& cursor = cursors_[kind];
    const bool procedure = kind == kProcedureNumber;
    const bool section = kind >= kFirstSection && kind - kFirstSection < parts.size();
    const auto base =
        procedure ? 0 : library.layout.section(section ? parts[kind - kFirstSection] : ".data").address;
    const uint64_t scale = section ? 8 : 1;
    const uint64_t index = procedure ? static_cast<uint64_t>(entry - procedures.begin())
                                     : (value - (base & ~uint64_t{7})) / scale;
    const uint64_t distance = index - cursor;
    const uint64_t shortStep =
        coder_.code(steps_, static_cast<uint32_t>(std::min<uint64_t>(distance, 255)),
                    {kind, hashOf({kind, recent_ & 7}), hashOf({kind, cursor == 0}),
                     hashOf({kind, recent_ & 63}), hashOf({kind, previousStep_[kind]})});
    const auto step = shortStep == 255 ? distances_.code(coder_, distance, 8, {}, {kind}) : shortStep;
    cursor += step;
    previousStep_[kind] = shortStep;
    recent_ = (recent_ << 3) | kind;
    if (procedure) return cursor < procedures.size() ? procedures[cursor] : 0;
    return (base & ~uint64_t{7}) + cursor * scale;
  }

  SymbolModel parts_{{.bits = 3, .contexts = 5, .tableBits = 12}};
  SymbolModel steps_{{.bits = 8, .contexts = 5, .tableBits = 14}};
  std::array<uint64_t, 8> cursors_{}, previousStep_{};
  uint64_t recent_ = 0;
  SymbolCoder& coder_;
  static constexpr uint32_t kCommon = 0xFFF2;  // for symbols that do not have a place yet

  static std::optional<uint64_t> find(const std::unordered_map<uint32_t, uint64_t>& values, uint32_t name) {
    const auto found = values.find(name);
    return found == values.end() ? std::nullopt : std::optional(found->second);
  }

  GuessedNumber named_{{.guesses = 4, .contexts = 3}};
  GuessedNumber unnamed_{{.guesses = 3, .contexts = 1}};
  GuessedNumber distances_{{.guesses = 1, .contexts = 1}};
  std::unordered_map<uint32_t, uint64_t> values_;       // by name, from earlier tables
  std::unordered_map<uint32_t, uint64_t> definitions_;  // by name, from the first library with it
  uint32_t wasOwn_ = 0;  // for the latest slots: whether the library itself has the symbol
};

/// Whether the table is in the order in which the linker leaves it.
bool isSorted(std::span<const Relocation> relocations) {
  return std::ranges::is_sorted(relocations, {}, &Relocation::symbolIndex);
}

void writeRelocations(Bytes& contents, const EcoffLayout& layout, std::span<const Relocation> relocations) {
  std::size_t entry = layout.section(".rel.dyn").offset;
  for (const Relocation& relocation : relocations) {
    writeLittleEndian(contents, entry, 8, relocation.relocationAddress);
    writeLittleEndian(contents, entry + 8, 4, relocation.symbolIndex << 8 | (relocation.type & 0xFF));
    writeLittleEndian(contents, entry + 12, 4, relocation.unused);
    entry += Library::kRelocationSize;
  }
}

// An Alpha stack descriptor gives the frame size, the saved registers
// and the length of the prologue. The code usually tells us all three.
// Lengths are in instructions and stack offsets are in quadwords.
void predictFrame(ByteView code, std::span<std::uint8_t> descriptor) {
  constexpr std::size_t kMaxInstructions = 32;
  descriptor[0] = 0x31;  // compact stack frame
  for (std::size_t i = 0; i < kMaxInstructions && 4 * (i + 1) <= code.size(); ++i) {
    const auto word = static_cast<uint32_t>(readLittleEndian(code, 4 * i, 4));
    const uint32_t op = word >> 26, a = field(word, 21, 5), b = field(word, 16, 5);
    const uint32_t immediate = field(word, 0, 16);
    if (op == kJump || op >= kFirstBranch) break;
    if (op == kLoadAddress && a == kStackPointer && b == kStackPointer && immediate >= 0x8000) {
      const uint32_t frame = (0x10000 - immediate) / 8;
      descriptor[4] = static_cast<std::uint8_t>(frame);
      descriptor[5] = static_cast<std::uint8_t>(frame >> 8);
      descriptor[6] = static_cast<std::uint8_t>(i);
    } else if (op == kStoreQuad && b == kStackPointer && a == kReturnAddress) {
      descriptor[1] = static_cast<std::uint8_t>(immediate / 8);
    } else if (op == kStoreQuad && b == kStackPointer && a >= 9 && a <= 15) {
      descriptor[3] |= 1u << (a - 8);
    } else if (op == 0x27 && b == kStackPointer && a >= 2 && a <= 9) {
      descriptor[2] |= 1u << (a - 2);  // floating-point register
    } else if (op == 0x11 && a == kZero && b == kReturnAddress && (immediate & 0xFFE0) == 0x400 &&
               descriptor[4] == 0 && descriptor[5] == 0) {
      // Moving the return address to another register instead of the stack.
      descriptor[0] = 0x33;
      descriptor[1] = kReturnAddress << 3;
      descriptor[2] = static_cast<std::uint8_t>(field(word, 0, 5));
    } else {
      continue;
    }
    descriptor[7] = static_cast<std::uint8_t>(i + 1);
  }
}

// In each .pdata entry the procedure is relative to the table, while
// its descriptor in .xdata is relative to the pointer itself.
Bytes predictUnwindInfo(ByteView contents, const EcoffLayout& layout) {
  const auto& table = layout.section(".pdata");
  const auto& text = layout.section(".text");
  const auto& data = layout.section(".xdata");
  Bytes predicted(data.size);
  const auto code = sectionBytes(contents, layout, ".text");
  for (std::size_t i = 0; i + Library::kProcedureSize <= table.size; i += Library::kProcedureSize) {
    const auto relative = [&](std::size_t at) {
      return signExtend(static_cast<uint32_t>(readLittleEndian(contents, table.offset + at, 4)), 32);
    };
    const uint64_t pointer = relative(i + 4);
    const uint64_t start = table.address + relative(i);
    const uint64_t offset = table.address + i + 4 + pointer - data.address;
    if (!pointer || !text.contains(start) || offset >= data.size || data.size - offset < 8) continue;
    predictFrame(code.subspan(start - text.address), std::span(predicted).subspan(offset, 8));
  }
  return predicted;
}

// Visit each non-pointer byte with a prediction available once the
// code and pointer streams have been decoded. XOR preserves every
// exception, including descriptors with other formats or no procedure.
template <typename Visit>
void visitRest(ByteView contents, const Library& library, Visit visit) {
  std::vector<char> isPointer(contents.size());
  for (const Relocation& relocation : library.readRelocations(contents)) {
    if (const auto offset = library.layout.offsetOf(relocation.relocationAddress, 8))
      std::fill_n(isPointer.begin() + static_cast<std::ptrdiff_t>(*offset), 8, 1);
  }
  const Bytes predicted = predictUnwindInfo(contents, library.layout);
  const auto start = library.layout.section(".xdata").offset;
  for (const Section& section : library.layout.sections()) {
    if (!isData(section)) continue;
    for (std::size_t i = section.offset; i < section.offset + section.size; ++i) {
      if (isPointer[i]) continue;
      const auto inFrame = i >= start && i - start < predicted.size();
      visit(i, inFrame ? predicted[i - start] : std::uint8_t{0});
    }
  }
}

}  // namespace

bool isObject(ByteView contents) {
  if (contents.size() < EcoffLayout::kFixedHeaderSize || contents[0] != 0x83 || contents[1] != 0x01)
    return false;
  Library library;
  const auto layout = EcoffLayout::read(contents);
  if (!layout || layout->sections().size() > kMaxSections) return false;
  library.layout = *layout;
  const auto areZeros = [&](std::size_t begin, std::size_t end) {
    return std::ranges::all_of(contents.subspan(begin, end - begin),
                               [](std::uint8_t byte) { return byte == 0; });
  };
  std::size_t end = EcoffLayout::headerSize(contents);
  for (const Section& section : layout->sections()) {
    if (section.size == 0) continue;
    if (section.offset < end || !areZeros(end, section.offset)) return false;
    end = section.offset + section.size;
  }
  // Tables may be filled up with zeros at the end.
  const auto isTableOf = [&](std::string_view name, std::size_t size) {
    const Section& section = layout->section(name);
    const std::size_t padding = section.size % size;
    return areZeros(section.offset + section.size - padding, section.offset + section.size);
  };
  NameInterner numbers;
  return areZeros(end, contents.size()) && isTableOf(".text", 4) &&
         isTableOf(".dynsym", Library::kSymbolSize) && isTableOf(".rel.dyn", Library::kRelocationSize) &&
         isTableOf(".pdata", Library::kProcedureSize) && isTableOf(".got", 8) &&
         library.readSymbols(contents, numbers);
}

ObjectCoder::ObjectCoder(const std::vector<File*>& files) {
  for (const File* file : files) objects_.push_back({.contents = file->contents, .library = {}});
}

void ObjectCoder::readLibraries() {
  NameInterner numbers;
  for (Object& object : objects_) {
    object.library.layout = EcoffLayout::read(object.contents).value();
    object.library.readSymbols(object.contents, numbers);
    object.library.readProcedures(object.contents);
  }
}

Bytes ObjectCoder::takeSections(const char* name) const {
  Bytes all;
  for (const Object& object : objects_) {
    const ByteView part = sectionBytes(object.contents, object.library.layout, name);
    all.insert(all.end(), part.begin(), part.end());
  }
  return all;
}

void ObjectCoder::codeSymbols(SymbolCoder& coder, const ReadNames& readNames,
                              std::span<std::promise<void>> ready) {
  EcoffRecordCoder records(coder);
  DynamicSymbolTableCoder symbols(coder);
  NameInterner numbers;
  for (Object& object : objects_) {
    records.code(std::span(object.contents).first(EcoffLayout::kFixedHeaderSize), 1);
    const std::size_t headerSize = EcoffLayout::headerSize(object.contents);
    records.code(std::span(object.contents)
                     .subspan(EcoffLayout::kFixedHeaderSize, headerSize - EcoffLayout::kFixedHeaderSize),
                 2);
    EcoffLayout& layout = object.library.layout;
    layout = EcoffLayout::read(object.contents).value();
    if (readNames) readNames(partOf(object.contents, layout.section(".dynstr")));
    for (const Section& section : layout.sections()) {
      if (section.size > 0 && !isData(section) && !isTable(section))
        records.code(partOf(object.contents, section), hashText(section.name));
    }
    symbols.code(object.contents, layout);
    object.library = {.layout = layout};
    object.library.readSymbols(object.contents, numbers);
    if (!ready.empty()) {
      ready.front().set_value();
      ready = ready.subspan(1);
    }
  }
}

void ObjectCoder::putConstants(ByteView constants) {
  for (Object& object : objects_) {
    const Section& section = object.library.layout.section(".rconst");
    std::ranges::copy(constants.first(section.size), partOf(object.contents, section).begin());
    constants = constants.subspan(section.size);
  }
}

void ObjectCoder::codeInstructions(SymbolCoder& coder, std::span<std::future<void>> symbols) {
  // When decompressing, the size of the code in later libraries is not known yet. Use the
  // size of the whole files instead, and count the rest of each when its code is done.
  const bool knowsSizes = symbols.empty();
  std::size_t total = 0;
  for (const Object& object : objects_)
    total += knowsSizes ? object.library.layout.section(".text").size : object.contents.size();
  progress::Stream progress(total);
  AlphaInstructionCoder instructions(coder);
  NameInterner numbers;
  for (Object& object : objects_) {
    if (!symbols.empty()) {
      symbols.front().get();
      symbols = symbols.subspan(1);
    }
    Library& library = object.library;
    CodeSection code = readCode(object.contents, library, numbers);
    subtractPredictedJumpHints(code);
    instructions.code(code, progress);
    if (!knowsSizes) progress.advance(object.contents.size() - 4 * code.words.size());
    // The hints have to wait for the global offset table.
    std::size_t offset = library.layout.section(".text").offset;
    for (const uint32_t word : code.words) {
      writeLittleEndian(object.contents, offset, 4, word);
      offset += 4;
    }
    library.procedures = std::move(code.procedures);
    auto function = code.functions.begin();
    for (Symbol& symbol : library.symbols) {
      if (symbol.isProcedure()) symbol.value = (function++)->address;
    }
  }
}

// It takes a while to find out about the order of the relocations, so a few threads share the work.
std::vector<LinkOrder> ObjectCoder::findOrders() const {
  constexpr std::size_t kThreads = 3;
  std::vector<LinkOrder> orders(objects_.size());
  parallelFor(
      objects_.size(),
      [&](std::size_t i) {
        orders[i].records = objects_[i].library.readRelocations(objects_[i].contents);
        if (!isSorted(orders[i].records)) return;
        const auto& sections = objects_[i].library.layout.sections();
        const auto number = [&](std::string_view name) {
          const auto found = std::ranges::find(sections, name, &Section::name);
          return found == sections.end() ? 0u : static_cast<uint32_t>(found - sections.begin()) + 1;
        };
        orders[i] = findLinkOrder(orders[i].records, {number(".xdata"), number(".sdata")});
      },
      kThreads);
  return orders;
}

void ObjectCoder::codePointers(SymbolCoder& coder) {
  const std::vector<LinkOrder> orders = findOrders();
  ProcedureTableCoder procedures(coder);
  RelocationCoder relocationCoder(coder);
  GotCoder offsets(coder);
  EcoffRecordCoder records(coder);
  GuessedNumber leftOver({.guesses = 1, .contexts = 1});
  uint64_t lastLeftOver = 0;
  // Only the code could tell where procedures are. Some others are left.
  for (Object& object : objects_) {
    const Section& table = object.library.layout.section(".dynsym");
    for (std::size_t i = 0; i < object.library.symbols.size(); ++i) {
      Symbol& symbol = object.library.symbols[i];
      if (!symbol.isProcedure()) continue;
      const std::size_t entry = table.offset + i * Library::kSymbolSize + 8;
      if (!std::ranges::binary_search(object.library.procedures, symbol.value)) {
        symbol.value =
            leftOver.code(coder, readLittleEndian(object.contents, entry, 8), 8, {lastLeftOver + 32}, {0});
        lastLeftOver = symbol.value;
      }
      writeLittleEndian(object.contents, entry, 8, symbol.value);
    }
    offsets.addDefinitions(object.library);
  }
  for (std::size_t i = 0; i < objects_.size(); ++i) {
    Bytes& contents = objects_[i].contents;
    const Library& library = objects_[i].library;
    const EcoffLayout& layout = library.layout;
    procedures.code(contents, library);

    std::vector<Relocation> relocations = orders[i].records;
    const bool sorts = coder.codeEvenly(isSorted(library.readRelocations(contents)), 1) != 0;
    relocationCoder.code(relocations, library, sectionBytes(contents, layout, ".rconst"),
                         sectionBytes(contents, layout, ".text"));
    if (sorts) relocationCoder.codeOrder(relocations, orders[i].positions);
    for (const Relocation& relocation : relocations) {
      if (const auto offset = layout.offsetOf(relocation.relocationAddress, 8))
        writeLittleEndian(contents, *offset, 8, relocation.value);
    }
    if (sorts) sortLikeLinker(relocations);
    writeRelocations(contents, layout, relocations);

    offsets.code(contents, library);

    const auto codeDerived = [&](const char* name, const Bytes& expected) {
      const auto part = partOf(contents, layout.section(name));
      if (coder.codeEvenly(std::ranges::equal(part, expected), 1) != 0) {
        std::ranges::copy(expected, part.begin());
      } else {
        records.code(part, hashText(name));
      }
    };
    codeDerived(".hash", library.makeHashSection());
    codeDerived(".msym", library.makeSymbolHashSection(sectionBytes(contents, layout, ".rel.dyn")));
  }
}

Bytes ObjectCoder::takeRest() const {
  Bytes rest;
  for (const Object& object : objects_)
    visitRest(object.contents, object.library, [&](std::size_t offset, std::uint8_t guess) {
      rest.push_back(object.contents[offset] ^ guess);
    });
  return rest;
}

void ObjectCoder::putRest(ByteView rest) {
  auto next = rest.begin();
  for (Object& object : objects_) {
    visitRest(object.contents, object.library, [&](std::size_t offset, std::uint8_t guess) {
      if (next != rest.end()) object.contents[offset] = *next++ ^ guess;
    });
  }
}

void ObjectCoder::moveTo(const std::vector<File*>& files) {
  NameInterner numbers;
  for (std::size_t i = 0; i < files.size(); ++i) {
    // By now, all that calls depend on is known.
    CodeSection code = readCode(objects_[i].contents, objects_[i].library, numbers);
    addPredictedJumpHints(code);
    std::size_t offset = objects_[i].library.layout.section(".text").offset;
    for (const uint32_t word : code.words) {
      writeLittleEndian(objects_[i].contents, offset, 4, word);
      offset += 4;
    }
    files[i]->contents = std::move(objects_[i].contents);
  }
}

}  // namespace silpack::mozilla
