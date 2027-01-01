#include "core/memory.h"

#include <cstdint>
#include <cstdlib>
#include <new>

#if defined(__linux__)
#include <sys/mman.h>
#endif

#include "core/fail.h"

namespace silpack::detail {
namespace {

constexpr std::size_t kAlignment = 128;
constexpr std::size_t kLargePage = std::size_t{1} << 21;

std::uintptr_t roundUp(std::uintptr_t n, std::size_t multiple) {
  return (n + multiple - 1) / multiple * multiple;
}

// Linux only uses large pages where a program asks for them. This is a hint: without them,
// everything works the same.
void askForLargePages([[maybe_unused]] void* memory, [[maybe_unused]] std::size_t bytes) {
#if defined(__linux__) && defined(MADV_HUGEPAGE)
  const auto begin = reinterpret_cast<std::uintptr_t>(memory);
  const std::uintptr_t first = roundUp(begin, kLargePage);
  const std::uintptr_t end = (begin + bytes) / kLargePage * kLargePage;
  if (first < end) madvise(reinterpret_cast<void*>(first), end - first, MADV_HUGEPAGE);
#endif
}

}  // namespace

void* allocateAligned(std::size_t bytes) {
  const std::size_t alignment = bytes >= kLargePage ? kLargePage : kAlignment;
  void* const memory = std::aligned_alloc(alignment, roundUp(bytes == 0 ? 1 : bytes, alignment));
  if (!memory) fail<std::bad_alloc>();
  if (bytes >= kLargePage) askForLargePages(memory, roundUp(bytes, alignment));
  return memory;
}

void freeAligned(void* memory) { std::free(memory); }

void* allocateZeros(std::size_t bytes, void*& block) {
  const std::size_t alignment = bytes >= kLargePage ? kLargePage : kAlignment;
  block = std::calloc(bytes + alignment, 1);
  if (!block) fail<std::bad_alloc>();
  void* const memory = reinterpret_cast<void*>(roundUp(reinterpret_cast<std::uintptr_t>(block), alignment));
  if (bytes >= kLargePage) askForLargePages(memory, bytes);
  return memory;
}

}  // namespace silpack::detail
