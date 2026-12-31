#include "files/ooffice/program_coder.h"

#include <algorithm>
#include <iterator>
#include <limits>
#include <optional>
#include <stdexcept>
#include <utility>

#include "files/ooffice/code_listing.h"
#include "files/ooffice/relocations.h"
#include "files/ooffice/stack_analysis.h"

namespace silpack::ooffice {

void ProgramCoder::code(const PeImage* parsed) {
  const bool isEncoding = parsed != nullptr;
  FieldCoder fields(&coder_);
  DataCoder data(fields, image_);
  const PeImage& layout = data.codeHeader(parsed);
  const std::uint32_t tableStart = layout.baseRelocFileOffset, tableSize = layout.baseRelocSize;

  // The relocations follow from the rest, if they are as usual.
  std::optional<Places> relocations;
  if (isEncoding) relocations = readRelocations(image_.subspan(tableStart, tableSize));
  const bool omitsRelocations = coder_.codeEvenly(relocations.has_value(), 1);

  std::size_t codeSize = 0;
  for (const PeImage::Section& section : layout.sections)
    if (section.isExecutable) codeSize += section.rawDataEnd - section.rawDataOffset;
  progress::Stream dataProgress(image_.size() - std::min(codeSize, image_.size()));
  progress::Stream codeProgress(codeSize);
  const auto codeBytes = [&](std::uint32_t start, std::uint32_t end) {
    data.codeBytes(start, end);
    if (start < end) dataProgress.advance(end - start);
  };

  std::uint32_t position = PeImage::kHeaderSize;
  for (const PeImage::Section& section : layout.sections) {
    codeBytes(position, section.rawDataOffset);
    position = section.rawDataEnd;
    if (section.isExecutable) continue;
    if (omitsRelocations && tableStart >= section.rawDataOffset && tableStart < section.rawDataEnd) {
      codeBytes(section.rawDataOffset, tableStart);
      codeBytes(tableStart + tableSize, section.rawDataEnd);
    } else if (section.rva == section.rawDataOffset) {
      data.codeAllButPointers(section.rawDataOffset, section.rawDataEnd, coder_, dataProgress);
    } else {
      codeBytes(section.rawDataOffset, section.rawDataEnd);
    }
  }
  codeBytes(position, static_cast<std::uint32_t>(image_.size()));

  Places places = data.pointers();
  codeInstructions(fields, layout, data, places, isEncoding, codeProgress);
  if (!omitsRelocations) return;
  std::sort(places.begin(), places.end());
  places = codeExceptions(places, relocations.value_or(Places{}), tableSize);
  const Bytes table = writeRelocations(places);
  if (table.size() != tableSize) throw std::runtime_error("invalid PE relocation table size");
  std::copy(table.begin(), table.end(), image_.begin() + tableStart);
}

void ProgramCoder::codeInstructions(FieldCoder& fields, const PeImage& layout, DataCoder& data,
                                    Places& places, bool isEncoding, progress::Stream& progress) {
  const auto codeSections = [&](X86InstructionCoder& code, progress::Stream* stream) {
    for (const PeImage::Section& section : layout.sections) {
      if (section.isExecutable) code.codeSection(section, stream);
    }
  };
  const auto finish = [&](const X86InstructionCoder::Facts* facts) {
    X86InstructionCoder code(fields, layout, image_, data.outline(), facts);
    codeSections(code, &progress);
    data.codePointers(code.functions(), code.mentioned());
    places.insert(places.end(), code.addresses().begin(), code.addresses().end());
  };
  if (!isEncoding) return finish(nullptr);

  FieldCoder nothing(nullptr);
  X86InstructionCoder dryRun(nothing, layout, image_, data.outline(), nullptr);
  codeSections(dryRun, nullptr);
  const StackAnalysis stack(image_, layout.imageBase, dryRun.listing());
  const X86InstructionCoder::Facts facts{dryRun.listing(), stack};
  finish(&facts);
}

ProgramCoder::Places ProgramCoder::codeExceptions(const Places& found, const Places& real,
                                                  std::size_t tableSize) {
  Places missing, wrong, result, corrected;
  std::set_difference(real.begin(), real.end(), found.begin(), found.end(), std::back_inserter(missing));
  std::set_difference(found.begin(), found.end(), real.begin(), real.end(), std::back_inserter(wrong));
  // Each relocation occupies at least two bytes. Only a place found
  // in the reconstructed program can be removed.
  codePlaces(missing, tableSize / 2);
  codePlaces(wrong, found.size());
  std::set_difference(found.begin(), found.end(), wrong.begin(), wrong.end(), std::back_inserter(result));
  if (result.size() > tableSize / 2 - missing.size()) throw std::runtime_error("too many PE relocations");
  std::merge(result.begin(), result.end(), missing.begin(), missing.end(), std::back_inserter(corrected));
  return corrected;
}

void ProgramCoder::codePlaces(Places& places, std::size_t maxCount) {
  const auto count = numbers_.code(coder_, static_cast<std::int64_t>(places.size()), 1);
  if (count < 0 || std::cmp_greater(count, maxCount)) throw std::runtime_error("invalid PE relocation count");
  places.resize(static_cast<std::size_t>(count));
  std::int64_t last = 0, step = 0;
  for (std::uint32_t& place : places) {
    step = numbers_.code(coder_, place - last, 2, static_cast<std::uint64_t>(step));
    if (step < 0 || step > std::numeric_limits<std::uint32_t>::max() - last)
      throw std::runtime_error("invalid PE relocation offset");
    last += step;
    place = static_cast<std::uint32_t>(last);
  }
}

}  // namespace silpack::ooffice
