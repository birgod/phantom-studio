#pragma once

#include <core/PhLog.hpp>

#include <memory>
#include <mutex>
#include <string>
#include <vector>

#include <spdlog/sinks/base_sink.h>

// Reads what actually reached the log, rather than a stand-in for it.
//
// Shared because two suites want it: one checks what a script printed, the
// other what the engine said about compiling it.
namespace {

class CapturingSink : public spdlog::sinks::base_sink<std::mutex> {
public:
  std::vector<std::string> lines;

  // Whether anything logged since the last clear mentions all of these.
  bool mentions(const std::vector<std::string> &parts) const {
    for (const std::string &line : lines) {
      bool all = true;
      for (const std::string &part : parts)
        all = all && line.find(part) != std::string::npos;
      if (all)
        return true;
    }
    return false;
  }

protected:
  void sink_it_(const spdlog::details::log_msg &msg) override {
    lines.emplace_back(msg.payload.data(), msg.payload.size());
  }
  void flush_() override {}
};

inline std::shared_ptr<CapturingSink> installSink() {
  auto sink = std::make_shared<CapturingSink>();
  PhLog::addSink(sink);
  return sink;
}

} // namespace
