#pragma once

#include <cstdint>
#include <span>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "core/model/context_mixing_predictor.h"
#include "core/progress.h"
#include "core/symbols/candidate_scorer.h"
#include "core/symbols/field_coder.h"
#include "core/symbols/field_model.h"
#include "files/ooffice/data_model.h"
#include "files/ooffice/function_table.h"
#include "files/ooffice/pe_image.h"

namespace silpack::ooffice {

// Codes what is stored outside the code. That happens in two steps, because many words are
// pointers, most of them to functions. Before the code, only what is not a pointer is coded, and
// where the pointers are. The rest follows when it is known where functions start and what the code
// refers to.
class DataCoder {
 public:
  DataCoder(FieldCoder& coder, std::span<std::uint8_t> image);

  /// Codes the headers, which tell how the rest is laid out.
  const PeImage& codeHeader(const PeImage* parsed);

  /// Codes a part of the image that has no pointers.
  void codeBytes(std::uint32_t start, std::uint32_t end);
  /// The first step for a part that has some.
  void codeAllButPointers(std::uint32_t start, std::uint32_t end, SymbolCoder& symbols,
                          progress::Stream& progress);
  /// The second step for all parts. `mentioned` are the addresses that occur in the code.
  void codePointers(const FunctionTable& functions, const std::unordered_set<std::uint32_t>& mentioned);

  /// Where the pointers are.
  const std::vector<std::uint32_t>& pointers() const { return pointers_; }
  /// The image with the same number for all pointers. That is what is known while the code is coded.
  ByteView outline() const { return outline_; }

 private:
  // Predicts plain bytes.
  class ByteModel {
   public:
    int bits() const { return 8; }
    BitProbability32 p1() const { return predictor_.p1(); }
    void update(int bit) { predictor_.update(bit); }
    void skip(std::uint8_t byte);

   private:
    ContextMixingPredictor predictor_{makeDataModel};
  };

  // A function in the order of the addresses.
  struct Place {
    std::uint32_t address = 0;
    bool isReferenced = false;
  };

  bool codeIsPointer(std::uint32_t position);
  void codeByte(std::uint32_t position);
  void codePointer(std::uint32_t position);
  std::uint32_t codeFunction(std::uint32_t position, std::uint32_t number);
  std::uint32_t codeAddress(std::uint32_t position, std::uint32_t address);
  void describeFunctions(std::uint32_t position);
  void describeAddresses(std::uint32_t position);

  std::uint32_t wordBefore(std::uint32_t position, std::uint32_t age) const;

  FieldCoder& coder_;
  PeImage layout_;
  std::span<std::uint8_t> image_;
  Bytes outline_;
  ByteModel bytes_;
  std::vector<std::uint32_t> pointers_;
  std::uint64_t kinds_ = 0;  // whether the last words were pointers, a bit each

  CandidateScorer functionCandidates_;
  CandidateScorer addressCandidates_;
  FieldModel isPointer_;
  FieldModel isFunction_;
  FieldModel function_;
  FieldModel address_;

  std::vector<Place> places_;
  std::vector<std::uint32_t> things_;         // where something other than a function starts, in order
  std::unordered_set<std::uint32_t> tables_;  // starts of tables that the code mentions
  std::uint32_t gap_ = 0;                     // words since the last pointer
  std::uint32_t slot_ = 0;                    // pointers since the start of the table
  std::uint64_t lastFunctions_ = 0;           // the latest in the low 16 bits
  std::uint64_t functionHistory_ = 0;         // a bit for each of the last pointers
  std::uint32_t lastAddress_ = 0;
  std::unordered_map<std::uint64_t, std::uint32_t> lastByGap_;
  std::unordered_map<std::uint64_t, std::uint32_t> followers_;  // what came next in the same situation
  std::vector<std::uint32_t> candidates_;
  std::vector<std::uint64_t> features_;
};

}  // namespace silpack::ooffice
