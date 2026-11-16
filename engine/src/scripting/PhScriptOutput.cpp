#include "scripting/PhScriptOutput.hpp"

#include "core/PhLog.hpp"

PhScriptOutput::PhScriptOutput(std::string languageName)
    : _languageName(std::move(languageName)) {}

void PhScriptOutput::write(Stream stream, std::string_view text) {
  if (text.empty())
    return;

  std::lock_guard lock(_mutex);
  std::string &pending = stream == Stream::Error ? _pendingError : _pendingOut;
  pending.append(text);

  size_t start = 0;
  for (size_t newline = pending.find('\n', start); newline != std::string::npos;
       newline = pending.find('\n', start)) {
    std::string line = pending.substr(start, newline - start);
    // A line that ended with \r\n keeps no carriage return in the log.
    if (!line.empty() && line.back() == '\r')
      line.pop_back();
    emit(stream, line);
    start = newline + 1;
  }
  pending.erase(0, start);
}

void PhScriptOutput::flush() {
  std::lock_guard lock(_mutex);
  if (!_pendingOut.empty()) {
    emit(Stream::Out, _pendingOut);
    _pendingOut.clear();
  }
  if (!_pendingError.empty()) {
    emit(Stream::Error, _pendingError);
    _pendingError.clear();
  }
}

void PhScriptOutput::emit(Stream stream, const std::string &line) {
  // A bare print() is a blank line, which says nothing worth an entry.
  if (line.empty())
    return;

  if (stream == Stream::Error)
    PH_LOG_ERROR("[{}] {}", _languageName, line);
  else
    PH_LOG_INFO("[{}] {}", _languageName, line);
}
