#pragma once

#include "core/PhObject.hpp"
#include "reflection/PhApi.hpp"
#include "scripting/PhConsoleTypes.hpp"
#include "scripting/PhScriptTypes.hpp"

#include <cstddef>
#include <memory>
#include <string>
#include <vector>

class PhScriptingServer;

class PH_API PhConsoleSession : public PhObject {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhConsoleSession();
  ~PhConsoleSession() override;

  PhConsoleSession(const PhConsoleSession &) = delete;
  PhConsoleSession &operator=(const PhConsoleSession &) = delete;
  PhConsoleSession(PhConsoleSession &&) = delete;
  PhConsoleSession &operator=(PhConsoleSession &&) = delete;

  const std::string &language() const;
  void setLanguage(const std::string &language);

  const std::string &prompt() const;
  void setPrompt(const std::string &prompt);

  const std::string &prelude() const;
  void setPrelude(const std::string &prelude);
  PhScriptResult runPrelude();

  size_t maxEntries() const;
  void setMaxEntries(size_t maxEntries);

  void setScriptingServer(PhScriptingServer *server);

  PhConsoleEntry submit(const std::string &code);
  PhConsoleEntry submitWithContext(const std::string &code,
                                   const PhScriptContext &context);
  PhScriptCompletionResult complete(const std::string &code,
                                    int64_t cursor = -1) const;
  void clear();

  std::vector<PhConsoleEntry> entries() const;
  PhConsoleEntry lastEntry() const;
  PhConsoleSnapshot snapshot() const;
};
