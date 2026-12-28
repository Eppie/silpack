#pragma once

#include <condition_variable>
#include <cstdio>
#include <mutex>
#include <string>
#include <thread>

// Shows how far the codec is, once a second, until destroyed. It draws on the terminal
// itself, so redirected output and logs stay clean. Without a terminal, it writes a line to
// stderr every 30 seconds instead.
class ProgressDisplay {
 public:
  ProgressDisplay(std::string name, bool compressing);
  ~ProgressDisplay();
  ProgressDisplay(const ProgressDisplay&) = delete;
  ProgressDisplay& operator=(const ProgressDisplay&) = delete;

 private:
  void run();
  std::string describe() const;

  const std::string name_;
  const bool compressing_;
  std::FILE* terminal_ = nullptr;
  bool ownsTerminal_ = false;
  bool stopping_ = false;
  std::mutex mutex_;
  std::condition_variable wake_;
  std::thread thread_;
};
