#pragma once

#include <cstddef>
#include <memory>

#include "core/bytes.h"
#include "core/coding/arithmetic_coder.h"
#include "core/file_model.h"

namespace silpack {

// Everything specific to one kind of file: how to recognize it, how to rearrange it before
// it is coded, and how to model it. This base class stands for a file that nothing is
// known about; override whatever can be improved on.
class FileFormat {
 public:
  virtual ~FileFormat() = default;

  virtual bool matches(ByteView input) const {
    static_cast<void>(input);
    return true;
  }

  /// Codes the whole input. By default, prepares it and predicts it byte by byte. Override
  /// both to code something other than bytes.
  virtual void encode(ByteView input, ArithmeticEncoder& encoder) const;
  /// Inverse of encode(). `size` is the size of the input.
  virtual Bytes decode(ArithmeticDecoder& decoder, std::size_t size) const;

  /// Rearranges the input to make it easier to predict. restore() must undo it exactly,
  /// and the size must stay the same.
  virtual Bytes prepare(ByteView input) const { return {input.begin(), input.end()}; }
  virtual Bytes restore(Bytes prepared) const { return prepared; }

  /// `history` outlives the model.
  virtual std::unique_ptr<FileModel> makeModel(const History& history) const {
    return std::make_unique<FileModel>(history);
  }

  /// Something that the input is expected to resemble, and that both sides know. The model learns
  /// from it before the first byte.
  virtual Bytes example() const { return {}; }

 protected:
  /// Codes bytes one by one, predicted by the shared model and that of makeModel().
  void encodeBytes(ByteView bytes, ArithmeticEncoder& encoder) const;
  Bytes decodeBytes(ArithmeticDecoder& decoder, std::size_t size) const;
};

}  // namespace silpack
