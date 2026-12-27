#pragma once

#include <cstdint>
#include <vector>

#include "core/bytes.h"
#include "core/contexts/context.h"
#include "core/input/history.h"
#include "core/model/aspect.h"

namespace silpack {

// What a particular kind of file adds to the shared model. Every function has a default
// that adds nothing, so a new kind of file can start empty and grow.
class FileModel {
 public:
  /// `history` must outlive this object.
  explicit FileModel(const History& history) : history_(history) {}
  FileModel(const FileModel&) = delete;
  FileModel& operator=(const FileModel&) = delete;
  virtual ~FileModel() = default;

  /// Takes in the byte that the history just took in.
  virtual void next(std::uint8_t byte) { static_cast<void>(byte); }

  // Asked once, before the first byte.

  /// Each context has room for the statistics of 2^tableBits() half bytes, in 64 bytes each.
  virtual int tableBits() const { return 20; }
  /// How fast the mixers learn, relative to the usual. Long and even texts do better slowly.
  virtual float mixerRateScale() const { return 1.0f; }

  // What these return may refer to this object, and is evaluated again for every byte.

  /// These come on top of the contexts that every file gets.
  virtual std::vector<Context> contexts() const { return {}; }
  /// Each aspect gets its own mixer in the first layer.
  virtual std::vector<Aspect> aspects() const { return {}; }
  /// The same for the second layer, which blends the results of the first.
  virtual std::vector<Aspect> mainAspects() const { return {}; }

  // Asked for every byte.

  /// The unit we are in the middle of, such as a word or a tag, up to this point.
  virtual std::uint64_t currentUnit() const { return history_.token(0); }

  /// A simpler version of the input to look for repeats in as well, such as its text
  /// without the markup. Null if there is none.
  virtual const Bytes* plainText() const { return nullptr; }
  /// Whether the next byte belongs to the plain text.
  virtual bool insidePlainText() const { return false; }

 protected:
  const History& history_;
};

}  // namespace silpack
