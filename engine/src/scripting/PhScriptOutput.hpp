#pragma once

#include "reflection/PhApi.hpp"

#include <mutex>
#include <string>
#include <string_view>

// What a script prints, on its way to the engine log.
//
// Every language has a print of some kind and none of them write whole lines:
// Python's print() writes the text and the newline separately, and a C# Write
// need never end one at all. Logging each fragment would shred every message
// across several entries, so the assembling happens here, once, rather than in
// each language plugin.
class PH_API PhScriptOutput {
public:
  enum class Stream { Out, Error };

  // `languageName` tags each line, so a message can be traced back to the
  // language that produced it.
  explicit PhScriptOutput(std::string languageName);

  // Take a fragment exactly as the script wrote it. Complete lines go to the
  // log; a trailing partial line waits for the newline that finishes it.
  void write(Stream stream, std::string_view text);

  // Emit whatever is still buffered. For the end of a call, where a script that
  // never wrote a newline would otherwise leave its last words unsaid.
  void flush();

private:
  void emit(Stream stream, const std::string &line);

  std::string _languageName;
  std::mutex _mutex; // scripts run on runtime threads, the log is shared
  std::string _pendingOut;
  std::string _pendingError;
};
