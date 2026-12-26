#include "files/mozilla/object_parts.h"

#include <algorithm>
#include <cstddef>
#include <functional>

#include "files/mozilla/code_coder.h"
#include "files/mozilla/object_file.h"
#include "files/mozilla/object_tables.h"

namespace silpack::mozilla {
namespace {

// Sections that are left out if they are what they should be.
struct Derived {
  bool hash = false;
  bool symbolHash = false;

  std::uint8_t toByte() const { return static_cast<std::uint8_t>(hash | symbolHash << 1); }
  static Derived fromByte(std::uint8_t byte) {
    return {.hash = (byte & 1) != 0, .symbolHash = (byte & 2) != 0};
  }

  bool leavesOut(const Section& section) const {
    return section.name == ".text" || (hash && section.name == ".hash") ||
           (symbolHash && section.name == ".msym");
  }
};

ByteView bytesOf(ByteView contents, const Section& section) {
  return contents.subspan(section.offset, section.size);
}

/// Calls `visit` with the offset and size of everything behind the headers that is not left out.
void visitKept(const ObjectLayout& layout, std::size_t begin, std::size_t end, Derived derived,
               const std::function<void(std::size_t, std::size_t)>& visit) {
  for (const Section& section : layout.sections()) {
    if (section.size == 0 || !derived.leavesOut(section)) continue;
    visit(begin, section.offset - begin);
    begin = section.offset + section.size;
  }
  visit(begin, end - begin);
}

}  // namespace

bool isObject(ByteView contents) {
  if (contents.size() < ObjectLayout::kFixedHeaderSize || contents[0] != 0x83 || contents[1] != 0x01)
    return false;
  const auto layout = ObjectLayout::read(contents);
  if (!layout || layout->section(".text").size % 4 != 0) return false;
  std::size_t end = ObjectLayout::headerSize(contents);
  for (const Section& section : layout->sections()) {
    if (section.size == 0) continue;
    if (section.offset < end) return false;
    end = section.offset + section.size;
  }
  return ObjectTables::read(contents, *layout).has_value();
}

Bytes takeTables(const std::vector<File*>& objects) {
  Bytes output;
  for (const File* object : objects) {
    const ByteView contents = object->contents;
    const auto layout = ObjectLayout::read(contents).value();
    const auto tables = ObjectTables::read(contents, layout).value();
    const Section& hash = layout.section(".hash");
    const Section& symbolHash = layout.section(".msym");
    const ByteView relocations = bytesOf(contents, layout.section(".rel.dyn"));
    const Derived derived = {
        .hash = std::ranges::equal(tables.makeHashSection(hash.size), bytesOf(contents, hash)),
        .symbolHash = std::ranges::equal(tables.makeSymbolHashSection(relocations, symbolHash.size),
                                         bytesOf(contents, symbolHash))};

    output.push_back(derived.toByte());
    const std::size_t headerSize = ObjectLayout::headerSize(contents);
    const auto append = [&](std::size_t offset, std::size_t size) {
      const ByteView part = contents.subspan(offset, size);
      output.insert(output.end(), part.begin(), part.end());
    };
    append(0, headerSize);
    visitKept(layout, headerSize, contents.size(), derived, append);
  }
  return output;
}

void restoreTables(ByteView tables, const std::vector<File*>& objects) {
  const auto take = [&](Bytes& contents, std::size_t offset, std::size_t size) {
    std::copy_n(tables.begin(), size, contents.begin() + static_cast<std::ptrdiff_t>(offset));
    tables = tables.subspan(size);
  };
  for (File* object : objects) {
    Bytes& contents = object->contents;
    const Derived derived = Derived::fromByte(tables.front());
    tables = tables.subspan(1);
    const std::size_t headerSize = ObjectLayout::headerSize(tables);
    take(contents, 0, headerSize);
    const auto layout = ObjectLayout::read(contents).value();
    visitKept(layout, headerSize, contents.size(), derived,
              [&](std::size_t offset, std::size_t size) { take(contents, offset, size); });

    const auto linked = ObjectTables::read(contents, layout).value();
    const auto put = [&](const char* name, const Bytes& bytes) {
      std::ranges::copy(bytes, contents.begin() + static_cast<std::ptrdiff_t>(layout.section(name).offset));
    };
    if (derived.hash) put(".hash", linked.makeHashSection(layout.section(".hash").size));
    if (derived.symbolHash) {
      const ByteView relocations = bytesOf(contents, layout.section(".rel.dyn"));
      put(".msym", linked.makeSymbolHashSection(relocations, layout.section(".msym").size));
    }
  }
}

void codeInstructions(const std::vector<File*>& objects, SymbolCoder& coder) {
  CodeCoder instructions(coder);
  NameNumbers numbers;
  for (File* object : objects) {
    const auto layout = ObjectLayout::read(object->contents).value();
    const auto tables = ObjectTables::read(object->contents, layout).value();
    const Section& text = layout.section(".text");
    const Section& offsetTable = layout.section(".got");
    CodeSection code{.address = text.address,
                     .globalPointer = layout.globalPointer(),
                     .slotsAddress = offsetTable.address,
                     .slots = tables.slots(bytesOf(object->contents, offsetTable), numbers),
                     .words = std::vector<std::uint32_t>(text.size / 4)};
    for (std::size_t i = 0; i < code.words.size(); ++i)
      code.words[i] = static_cast<std::uint32_t>(readNumber(object->contents, text.offset + 4 * i, 4));
    instructions.code(code);
    for (std::size_t i = 0; i < code.words.size(); ++i)
      writeNumber(object->contents, text.offset + 4 * i, 4, code.words[i]);
  }
}

}  // namespace silpack::mozilla
