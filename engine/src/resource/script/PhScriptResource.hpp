#pragma once

#include "reflection/PhApi.hpp"
#include "resource/text/PhTextResource.hpp"
#include "scripting/PhScriptTypes.hpp"

#include <cstdint>
#include <string>

// A text resource the engine can run. Everything about holding and persisting
// the source lives in PhTextResource; what a script adds is the language it is
// written in.
class PH_API PhScriptResource : public PhTextResource {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhScriptResource();
  ~PhScriptResource() override;

  PhScriptResource(const PhScriptResource &) = delete;
  PhScriptResource &operator=(const PhScriptResource &) = delete;
  PhScriptResource(PhScriptResource &&) = delete;
  PhScriptResource &operator=(PhScriptResource &&) = delete;

  const std::string &language() const;
  void setLanguage(const std::string &language);

  void setSourcePath(const std::string &path) override;

  PhScriptResult run() const;
  PhScriptResult runWithContext(const PhScriptContext &context) const;
  PhScriptCompletionResult complete(int64_t cursor = -1) const;

  // Empty when no registered backend claims the path's extension.
  static std::string inferLanguageForPath(const std::string &path);

  // The languages this build can run, newline-joined, for the panel's dropdown
  // (PhMeta "options_method"). From the registered backends, so a language a
  // plugin brings appears without this file changing -- and so the row cannot
  // offer one nothing would run.
  std::string languageOptions() const;
};
