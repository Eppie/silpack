#pragma once

#include <condition_variable>
#include <cstdio>
#include <mutex>
#include <thread>

// Shows how far the codec is, once a second, until destroyed. It draws on the terminal
// itself, so redirected output and logs stay clean. Without a terminal, it writes a line to
// stderr every 30 seconds instead.
class ProgressDisplay {
 public:
  /// The name is borrowed from argv and must outlive this display.
  ProgressDisplay(const char* name, bool compressing);
  ~ProgressDisplay();
  ProgressDisplay(const ProgressDisplay&) = delete;
  ProgressDisplay& operator=(const ProgressDisplay&) = delete;

 private:
  void run();
  void draw() const;

  const char* const name_;
  const bool compressing_;
  std::FILE* terminal_ = nullptr;
  bool ownsTerminal_ = false;
  bool stopping_ = false;
  std::mutex mutex_;
  std::condition_variable wake_;
  std::thread thread_;
};
