#include "files/samba/samba_gif.h"

#include <algorithm>
#include <utility>

#include "core/gif/gif.h"

namespace silpack::samba {
namespace {

// The first sub-block gives the default size. Record only departures
// before the final block, which uses however many bytes are left.
bool unpackPicture(gif::Reader& reader, const gif::Image& image, GifPicture& picture) {
  gif::DataSubBlocks blocks;
  if (!reader.readBlocks(blocks)) return false;
  const auto& sizes = blocks.sizes;
  if (sizes.size() > 1) picture.blockSize = sizes[0];
  for (std::uint32_t i = 0; i + 1 < sizes.size(); ++i) {
    if (sizes[i] != picture.blockSize) picture.oddBlocks.push_back({i, sizes[i]});
  }
  gif::LzwTrace trace;
  auto pixels = gif::decodeLzw(blocks.data, image, &trace);
  if (!pixels || pixels->empty()) return false;
  picture.pixels = std::move(*pixels);
  picture.spareBytes = trace.spareBytes;
  picture.exceptions = std::move(trace.exceptions);
  return true;
}

void packPicture(Bytes& file, const GifPicture& picture) {
  auto packed =
      gif::encodeLzw(picture.pixels, picture.lzwMinimumCodeSize, gif::kMaxCodes, picture.exceptions);
  packed.resize(packed.size() + picture.spareBytes);
  auto odd = picture.oddBlocks.begin();
  gif::appendBlocks(file, packed, [&](std::size_t number) {
    const bool isOdd = odd != picture.oddBlocks.end() && odd->number == number;
    return isOdd ? (odd++)->size : picture.blockSize;
  });
}

std::optional<SambaGif> read(ByteView input, bool frameOnly) {
  SambaGif result;
  gif::Reader reader(input, &result.frame);
  if (!reader.header(gif::Reader::Signature::kGif)) return std::nullopt;
  while (const auto image = reader.nextImage()) {
    auto& picture = result.pictures.emplace_back();
    picture.place = result.frame.size();
    picture.width = image->width;
    picture.height = image->height;
    picture.colors.assign(image->colors.begin(), image->colors.end());
    picture.lzwMinimumCodeSize = image->lzwMinimumCodeSize;
    if (!frameOnly && !unpackPicture(reader, *image, picture)) return std::nullopt;
  }
  if (!reader.ended()) return std::nullopt;
  return result;
}

}  // namespace

std::optional<SambaGif> unpackGif(ByteView file) {
  auto gif = read(file, false);
  if (!gif || !std::ranges::equal(packGif(*gif), file)) return std::nullopt;
  return gif;
}

std::optional<SambaGif> readGifFrame(ByteView input) { return read(input, true); }

Bytes packGif(const SambaGif& gif) {
  Bytes file;
  auto next = gif.frame.begin();
  const auto addFrameUpTo = [&](std::vector<std::uint8_t>::const_iterator end) {
    file.insert(file.end(), next, end);
    next = end;
  };
  for (const GifPicture& picture : gif.pictures) {
    addFrameUpTo(gif.frame.begin() + static_cast<std::ptrdiff_t>(picture.place));
    packPicture(file, picture);
  }
  addFrameUpTo(gif.frame.end());
  return file;
}

}  // namespace silpack::samba
