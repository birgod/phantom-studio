#pragma once

#include <core/PhLog.hpp>

#include <memory>
#include <string>
#include <vector>

// Reads what actually reached the log, rather than a stand-in for it.
//
// Shared because two suites want it: one checks what a script printed, the
// other what the engine said about compiling it. Both log from the test's own
// thread and read after the call returns.
namespace {

class CapturingSink : public PhLog::Sink {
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

  void write(const PhLog::Record &record) override {
    lines.emplace_back(record.message);
  }
};

inline std::shared_ptr<CapturingSink> installSink() {
  auto sink = std::make_shared<CapturingSink>();
  PhLog::addSink(sink);
  return sink;
}

} // namespace
