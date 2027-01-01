#include "progress_display.h"

#include <chrono>

#if __has_include(<unistd.h>)
#include <unistd.h>
#endif

#include "core/progress.h"

namespace {

bool isTerminal(std::FILE* file) {
#if __has_include(<unistd.h>)
  return isatty(fileno(file)) != 0;
#else
  static_cast<void>(file);
  return false;
#endif
}

void formatTime(char (&text)[32], double seconds) {
  const auto total = static_cast<long>(seconds + 0.5);
  if (total >= 3600) {
    std::snprintf(text, sizeof text, "%ld:%02ld:%02ld", total / 3600, total / 60 % 60, total % 60);
  } else {
    std::snprintf(text, sizeof text, "%ld:%02ld", total / 60, total % 60);
  }
}

}  // namespace

ProgressDisplay::ProgressDisplay(const char* name, bool compressing) : name_(name), compressing_(compressing) {
  if (isTerminal(stderr)) {
    terminal_ = stderr;
  } else {
    terminal_ = std::fopen("/dev/tty", "w");
    ownsTerminal_ = terminal_ != nullptr;
  }
  silpack::progress::enable();
  thread_ = std::thread([this] { run(); });
}

ProgressDisplay::~ProgressDisplay() {
  {
    const std::lock_guard lock(mutex_);
    stopping_ = true;
  }
  wake_.notify_all();
  thread_.join();
  if (ownsTerminal_) std::fclose(terminal_);
}

void ProgressDisplay::run() {
  const auto interval = std::chrono::seconds(terminal_ ? 1 : 30);
  bool drawn = false;
  std::unique_lock lock(mutex_);
  while (!wake_.wait_for(lock, interval, [this] { return stopping_; })) {
    draw();
    drawn = true;
  }
  if (drawn && terminal_) {
    std::fputs("\r\033[K", terminal_);
    std::fflush(terminal_);
  }
}

// Every field has a fixed width, and the line fits a terminal with 80 columns:
// name, share of the time, elapsed, time left, input -> output, speed, compressed / original.
void ProgressDisplay::draw() const {
  const auto now = silpack::progress::report();
  const bool known = now.secondsLeft >= 0;
  char done[8] = "--";
  if (known) std::snprintf(done, sizeof done, "%.0f", 100 * now.seconds / (now.seconds + now.secondsLeft));
  char elapsed[32], remaining[32] = "--:--";
  formatTime(elapsed, now.seconds);
  if (known) formatTime(remaining, now.secondsLeft);
  char line[160], text[160];
  std::snprintf(line, sizeof line, "%-8s %3s%% %7s  ETA %7s", name_, done, elapsed, remaining);
  if (now.stage) {
    std::snprintf(text, sizeof text, "  %s %5.1f%%", now.stage, 100 * now.stageDone);
  } else if (now.original > 0) {
    const double from = compressing_ ? now.original : now.coded;
    const double to = compressing_ ? now.coded : now.original;
    std::snprintf(text, sizeof text, "  %6.2f -> %5.2f MB  %7.1f KB/s  %6.2f%%", from / 1e6, to / 1e6,
                  now.original / now.seconds / 1000, 100 * now.coded / now.original);
  } else {
    std::snprintf(text, sizeof text, "  preparing");
  }
  if (terminal_) {
    std::fprintf(terminal_, "\r%s%s\033[K", line, text);
    std::fflush(terminal_);
  } else {
    std::fprintf(stderr, "%s%s\n", line, text);
  }
}
